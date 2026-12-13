#include <openvr_driver.h>

#include <arpa/inet.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include "bridge_protocol.hpp"

namespace sb = standable_bridge;
using Clock = std::chrono::steady_clock;

// Without host traffic for this long, proxies are disconnected rather than left frozen
// at their last pose, and any physical trackers hidden on Standable's behalf reappear.
constexpr auto kHostTimeout = std::chrono::seconds(1);
// A host that stays silent this long is relaunched; run-host.sh's lock makes extra
// attempts harmless while a host is starting or still waiting for Standable's GUI, so a
// relaunched GUI gets a fresh host within about a second.
constexpr auto kRespawnAfter = std::chrono::seconds(3);
constexpr auto kRespawnInterval = std::chrono::seconds(5);
// Captured poses older than this are not substituted for a hidden device's raw pose.
constexpr double kCaptureMaxAge = 0.5;

// Launch the Proton estimator host alongside SteamVR. Best-effort: a missing
// script or fork failure only disables auto-start, never driver init. The host
// exits on its own when native bridge traffic stops, so SteamVR shutdown needs
// no special handling. The intermediate child is reaped at once so no zombie is
// left in vrserver.
static void SpawnHost() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&SpawnHost), &info) == 0 || info.dli_fname == nullptr) return;
    const std::string self(info.dli_fname);
    const std::string script = self.substr(0, self.find_last_of('/')) + "/run-host.sh";
    if (access(script.c_str(), X_OK) != 0) return;
    const pid_t pid = fork();
    if (pid < 0) return;
    if (pid > 0) {
        waitpid(pid, nullptr, 0);
        return;
    }
    setsid();
    if (fork() != 0) _exit(0);
    const int devnull = open("/dev/null", O_RDWR);
    if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        if (devnull > STDERR_FILENO) close(devnull);
    }
    execl(script.c_str(), script.c_str(), "--auto", static_cast<char*>(nullptr));
    _exit(127);
}

// Standable on Windows hooks IVRServerDriverHost::TrackedDevicePoseUpdated inside
// vrserver to hide physical trackers linked to a proxy. Under Proton that hook only
// reaches the host's stand-in server, so the host reports which devices it suppressed
// and this hook hides them in the real vrserver. Original poses are captured first so
// Standable keeps following the trackers it hides.
namespace pose_hook {

using PoseUpdated = void (*)(vr::IVRServerDriverHost*, uint32_t, const vr::DriverPose_t&, uint32_t);

struct Captured {
    std::mutex lock;
    vr::DriverPose_t pose{};
    Clock::time_point at{};
    bool have = false;
};

std::atomic<PoseUpdated> original{nullptr};
void** patched_slot = nullptr;
std::array<std::atomic<bool>, sb::kMaxDevices> hidden{};
std::array<std::atomic<uint32_t>, sb::kMaxDevices> updates{};
std::array<Captured, sb::kMaxDevices> captured;

void Hooked(vr::IVRServerDriverHost* self, uint32_t device, const vr::DriverPose_t& pose, uint32_t size) {
    const PoseUpdated next = original.load();
    if (device < sb::kMaxDevices && size >= sizeof(vr::DriverPose_t)) {
        updates[device].fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> guard(captured[device].lock);
            captured[device].pose = pose;
            captured[device].at = Clock::now();
            captured[device].have = true;
        }
        if (hidden[device].load(std::memory_order_relaxed)) {
            // Match Standable's own Windows detour: it only clears deviceIsConnected and
            // keeps the pose valid. Also invalidating the pose left SteamVR seeing a
            // motionless device, so after power.turnOffControllersTimeout (300 s) it put
            // the hidden tracker in standby and the Lighthouse driver powered it off.
            vr::DriverPose_t masked = pose;
            masked.deviceIsConnected = false;
            next(self, device, masked, sizeof(masked));
            return;
        }
    }
    next(self, device, pose, size);
}

int ProtectionOf(const void* address) {
    FILE* maps = std::fopen("/proc/self/maps", "r");
    if (!maps) return -1;
    const auto target = reinterpret_cast<uintptr_t>(address);
    char line[512];
    int protection = -1;
    while (std::fgets(line, sizeof(line), maps)) {
        unsigned long start = 0, end = 0;
        char perms[5]{};
        if (std::sscanf(line, "%lx-%lx %4s", &start, &end, perms) != 3) continue;
        if (target < start || target >= end) continue;
        protection = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) |
                     (perms[2] == 'x' ? PROT_EXEC : 0);
        break;
    }
    std::fclose(maps);
    return protection;
}

bool WriteSlot(void** slot, void* value) {
    const auto page_size = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    void* page = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(slot) & ~(page_size - 1));
    const int protection = ProtectionOf(slot);
    if (protection < 0) return false;
    const bool writable = protection & PROT_WRITE;
    if (!writable && mprotect(page, page_size, protection | PROT_WRITE) != 0) return false;
    __atomic_store_n(slot, value, __ATOMIC_SEQ_CST);
    if (!writable) mprotect(page, page_size, protection);
    return true;
}

// The vtable is shared by every driver's host object, so one patch covers lighthouse
// and other drivers too. Slot 1 is TrackedDevicePoseUpdated (after TrackedDeviceAdded).
bool Install(vr::IVRServerDriverHost* host) {
    if (!host) return false;
    void** slot = &(*reinterpret_cast<void***>(host))[1];
    if (*slot == reinterpret_cast<void*>(&Hooked)) return true;
    original.store(reinterpret_cast<PoseUpdated>(*slot));
    if (!WriteSlot(slot, reinterpret_cast<void*>(&Hooked))) return false;
    patched_slot = slot;
    return true;
}

void Remove() {
    for (auto& entry : hidden) entry.store(false);
    if (patched_slot && *patched_slot == reinterpret_cast<void*>(&Hooked)) {
        WriteSlot(patched_slot, reinterpret_cast<void*>(original.load()));
    }
    patched_slot = nullptr;
}

bool Latest(uint32_t device, vr::DriverPose_t& pose, double& age_seconds) {
    std::lock_guard<std::mutex> guard(captured[device].lock);
    if (!captured[device].have) return false;
    pose = captured[device].pose;
    age_seconds = std::chrono::duration<double>(Clock::now() - captured[device].at).count();
    return true;
}

} // namespace pose_hook

static vr::HmdQuaternion_t Multiply(const vr::HmdQuaternion_t& a, const vr::HmdQuaternion_t& b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

static void Rotate(const vr::HmdQuaternion_t& q, const double in[3], double out[3]) {
    const double t[3] = {2 * (q.y * in[2] - q.z * in[1]), 2 * (q.z * in[0] - q.x * in[2]),
                         2 * (q.x * in[1] - q.y * in[0])};
    out[0] = in[0] + q.w * t[0] + (q.y * t[2] - q.z * t[1]);
    out[1] = in[1] + q.w * t[1] + (q.z * t[0] - q.x * t[2]);
    out[2] = in[2] + q.w * t[2] + (q.x * t[1] - q.y * t[0]);
}

// Convert a driver pose to the raw tracking-space form GetRawTrackedDevicePoses
// reports, extrapolated to now, for a device whose real pose SteamVR no longer sees.
static void ToRawPose(const vr::DriverPose_t& pose, double age_seconds, sb::InputPose& out) {
    const auto& world = pose.qWorldFromDriverRotation;
    double head[3], local[3], position[3], velocity[3], angular[3];
    Rotate(pose.qRotation, pose.vecDriverFromHeadTranslation, head);
    for (int i = 0; i < 3; ++i) local[i] = pose.vecPosition[i] + head[i];
    Rotate(world, local, position);
    Rotate(world, pose.vecVelocity, velocity);
    Rotate(world, pose.vecAngularVelocity, angular);
    auto rotation = Multiply(world, Multiply(pose.qRotation, pose.qDriverFromHeadRotation));

    const double dt = std::clamp(age_seconds - pose.poseTimeOffset, 0.0, 0.1);
    for (int i = 0; i < 3; ++i) {
        position[i] += pose.vecWorldFromDriverTranslation[i] + velocity[i] * dt;
    }
    const double speed = std::sqrt(angular[0] * angular[0] + angular[1] * angular[1] +
                                   angular[2] * angular[2]);
    if (speed > 1e-9) {
        const double half = speed * dt / 2, s = std::sin(half) / speed;
        rotation = Multiply({std::cos(half), angular[0] * s, angular[1] * s, angular[2] * s}, rotation);
    }

    const double w = rotation.w, x = rotation.x, y = rotation.y, z = rotation.z;
    const double m[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                            {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                            {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) out.matrix[row * 4 + col] = static_cast<float>(m[row][col]);
        out.matrix[row * 4 + 3] = static_cast<float>(position[row]);
        out.velocity[row] = static_cast<float>(velocity[row]);
        out.angular_velocity[row] = static_cast<float>(angular[row]);
    }
    out.tracking_result = pose.result;
    out.pose_valid = pose.poseIsValid;
    out.connected = pose.deviceIsConnected;
}

static vr::DriverPose_t DecodePose(const sb::OutputPose& in) {
    vr::DriverPose_t out{};
    out.poseTimeOffset = in.pose_time_offset;
    out.qWorldFromDriverRotation = {in.world_from_driver_rotation[0], in.world_from_driver_rotation[1],
                                    in.world_from_driver_rotation[2], in.world_from_driver_rotation[3]};
    std::memcpy(out.vecWorldFromDriverTranslation, in.world_from_driver_translation,
                sizeof(out.vecWorldFromDriverTranslation));
    out.qDriverFromHeadRotation = {in.driver_from_head_rotation[0], in.driver_from_head_rotation[1],
                                   in.driver_from_head_rotation[2], in.driver_from_head_rotation[3]};
    std::memcpy(out.vecDriverFromHeadTranslation, in.driver_from_head_translation,
                sizeof(out.vecDriverFromHeadTranslation));
    std::memcpy(out.vecPosition, in.position, sizeof(out.vecPosition));
    std::memcpy(out.vecVelocity, in.velocity, sizeof(out.vecVelocity));
    std::memcpy(out.vecAcceleration, in.acceleration, sizeof(out.vecAcceleration));
    out.qRotation = {in.rotation[0], in.rotation[1], in.rotation[2], in.rotation[3]};
    std::memcpy(out.vecAngularVelocity, in.angular_velocity, sizeof(out.vecAngularVelocity));
    std::memcpy(out.vecAngularAcceleration, in.angular_acceleration, sizeof(out.vecAngularAcceleration));
    out.result = static_cast<vr::ETrackingResult>(in.tracking_result);
    out.poseIsValid = in.pose_valid != 0;
    out.willDriftInYaw = in.will_drift_in_yaw != 0;
    out.shouldApplyHeadModel = in.should_apply_head_model != 0;
    out.deviceIsConnected = in.connected != 0;
    return out;
}

class Tracker final : public vr::ITrackedDeviceServerDriver {
public:
    explicit Tracker(const char* serial) : serial_(serial) {
        pose_.qWorldFromDriverRotation.w = 1.0;
        pose_.qDriverFromHeadRotation.w = 1.0;
        pose_.qRotation.w = 1.0;
        pose_.result = vr::TrackingResult_Uninitialized;
    }

    vr::EVRInitError Activate(uint32_t object_id) override {
        object_id_ = object_id;
        const auto container = vr::VRProperties()->TrackedDeviceToPropertyContainer(object_id);
        vr::VRProperties()->SetStringProperty(container, vr::Prop_TrackingSystemName_String, "standable");
        vr::VRProperties()->SetStringProperty(container, vr::Prop_ModelNumber_String, "Standable Virtual Tracker");
        vr::VRProperties()->SetStringProperty(container, vr::Prop_ManufacturerName_String, "Standable");
        vr::VRProperties()->SetStringProperty(container, vr::Prop_RenderModelName_String,
                                               "{htc}vr_tracker_vive_1_0");
        vr::VRProperties()->SetInt32Property(container, vr::Prop_DeviceClass_Int32,
                                             vr::TrackedDeviceClass_GenericTracker);
        vr::VRProperties()->SetBoolProperty(container, vr::Prop_DeviceCanPowerOff_Bool, false);
        vr::VRProperties()->SetStringProperty(container, vr::Prop_InputProfilePath_String,
                                               "{standable}/input/standable_tracker_profile.json");
        vr::VRProperties()->SetStringProperty(container, vr::Prop_ControllerType_String,
                                               "standable_tracker");
        vr::VRProperties()->SetStringProperty(container, vr::Prop_RegisteredDeviceType_String,
                                               (std::string("standable/") + serial_).c_str());
        return vr::VRInitError_None;
    }
    void Deactivate() override { object_id_ = vr::k_unTrackedDeviceIndexInvalid; }
    void EnterStandby() override {}
    void* GetComponent(const char*) override { return nullptr; }
    void DebugRequest(const char*, char* response, uint32_t size) override {
        if (response && size) response[0] = '\0';
    }
    vr::DriverPose_t GetPose() override { return pose_; }
    uint32_t ObjectId() const { return object_id_; }

    void Submit(const sb::OutputPose& pose) {
        pose_ = DecodePose(pose);
        Publish();
    }

    void MarkLost() {
        pose_.poseIsValid = false;
        pose_.deviceIsConnected = false;
        pose_.result = vr::TrackingResult_Uninitialized;
        Publish();
    }

    void ApplyProperty(const sb::PropertyPacket& packet) {
        if (object_id_ == vr::k_unTrackedDeviceIndexInvalid ||
            packet.data_size > sb::kMaxPropertyBytes) return;
        const auto container = vr::VRProperties()->TrackedDeviceToPropertyContainer(object_id_);
        const auto property = static_cast<vr::ETrackedDeviceProperty>(packet.property);
        const auto write_type = static_cast<vr::EPropertyWriteType>(packet.write_type);
        if (write_type == vr::PropertyWrite_Set) {
            vr::VRProperties()->SetProperty(container, property,
                                            const_cast<std::uint8_t*>(packet.data),
                                            packet.data_size, packet.tag);
        } else if (write_type == vr::PropertyWrite_Erase) {
            vr::VRProperties()->EraseProperty(container, property);
        } else if (write_type == vr::PropertyWrite_SetError) {
            vr::VRProperties()->SetPropertyError(
                container, property, static_cast<vr::ETrackedPropertyError>(packet.set_error));
        }
    }

private:
    void Publish() {
        if (object_id_ != vr::k_unTrackedDeviceIndexInvalid) {
            vr::VRServerDriverHost()->TrackedDevicePoseUpdated(object_id_, pose_, sizeof(pose_));
        }
    }

    std::string serial_;
    uint32_t object_id_ = vr::k_unTrackedDeviceIndexInvalid;
    vr::DriverPose_t pose_{};
};

class Provider final : public vr::IServerTrackedDeviceProvider {
public:
    vr::EVRInitError Init(vr::IVRDriverContext* context) override {
        VR_INIT_SERVER_DRIVER_CONTEXT(context);
        socket_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (socket_ < 0) return vr::VRInitError_Driver_Failed;
        const int flags = fcntl(socket_, F_GETFL, 0);
        fcntl(socket_, F_SETFL, flags | O_NONBLOCK);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(sb::kOutputPort);
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(socket_, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
            close(socket_);
            socket_ = -1;
            return vr::VRInitError_Driver_Failed;
        }
        destination_.sin_family = AF_INET;
        destination_.sin_port = htons(sb::kInputPort);
        destination_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        static constexpr const char* names[sb::kTrackerCount] = {
            "Hips", "Chest", "Elbow Left", "Elbow Right",
            "Knee Left", "Knee Right", "Foot Left", "Foot Right"
        };
        static constexpr const char* roles[sb::kTrackerCount] = {
            "TrackerRole_Waist", "TrackerRole_Chest",
            "TrackerRole_LeftElbow", "TrackerRole_RightElbow",
            "TrackerRole_LeftKnee", "TrackerRole_RightKnee",
            "TrackerRole_LeftFoot", "TrackerRole_RightFoot"
        };
        for (uint32_t i = 0; i < sb::kTrackerCount; ++i) {
            trackers_[i] = std::make_unique<Tracker>(names[i]);
            vr::VRServerDriverHost()->TrackedDeviceAdded(names[i], vr::TrackedDeviceClass_GenericTracker,
                                                         trackers_[i].get());
            const std::string device_path = std::string("/devices/standable/") + names[i];
            vr::EVRSettingsError settings_error = vr::VRSettingsError_None;
            vr::VRSettings()->SetString(vr::k_pch_Trackers_Section, device_path.c_str(), roles[i],
                                        &settings_error);
        }
        vr::VRDriverLog()->Log(pose_hook::Install(vr::VRServerDriverHost())
            ? "Standable Linux bridge initialized; linked-tracker hiding available"
            : "Standable Linux bridge initialized; pose hook failed, linked trackers stay visible");
        init_time_ = Clock::now();
        last_spawn_ = init_time_;
        SpawnHost();
        return vr::VRInitError_None;
    }

    void Cleanup() override {
        pose_hook::Remove();
        if (socket_ >= 0) close(socket_);
        socket_ = -1;
        trackers_ = {};
        VR_CLEANUP_SERVER_DRIVER_CONTEXT();
    }
    const char* const* GetInterfaceVersions() override { return vr::k_InterfaceVersions; }
    void RunFrame() override {
        SendInputPoses();
        // Refresh identity/class/role data often enough for controller hotplug and
        // hand-tracking transitions to reach the Windows driver's event loop promptly.
        if (sequence_ % 20 == 0) SendDeviceMetadata();
        ReceiveOutput();
        SuperviseHost();
    }
    bool ShouldBlockStandbyMode() override { return false; }
    void EnterStandby() override {}
    void LeaveStandby() override {}

private:
    bool IsBridgeTracker(uint32_t object_id) const {
        for (const auto& tracker : trackers_) {
            if (tracker && tracker->ObjectId() == object_id) return true;
        }
        return false;
    }

    void SendInputPoses() {
        sb::InputPacket packet{};
        packet.header = {sb::kMagic, sb::kVersion, sb::kInputPoses, sequence_++};
        std::array<vr::TrackedDevicePose_t, sb::kMaxDevices> poses{};
        vr::VRServerDriverHost()->GetRawTrackedDevicePoses(0.0f, poses.data(), poses.size());
        for (uint32_t i = 0; i < sb::kMaxDevices; ++i) {
            // Never feed our output trackers back into Standable as potential physical inputs.
            // Its calibration/linking logic otherwise creates a self-referential frozen pose.
            if (IsBridgeTracker(i)) continue;
            // SteamVR only sees a hidden tracker as disconnected; Standable needs its real pose.
            vr::DriverPose_t original{};
            double age = 0.0;
            if (pose_hook::hidden[i].load(std::memory_order_relaxed) &&
                pose_hook::Latest(i, original, age) && age < kCaptureMaxAge) {
                ToRawPose(original, age, packet.poses[i]);
                continue;
            }
            std::memcpy(packet.poses[i].matrix, poses[i].mDeviceToAbsoluteTracking.m,
                        sizeof(packet.poses[i].matrix));
            std::memcpy(packet.poses[i].velocity, poses[i].vVelocity.v,
                        sizeof(packet.poses[i].velocity));
            std::memcpy(packet.poses[i].angular_velocity, poses[i].vAngularVelocity.v,
                        sizeof(packet.poses[i].angular_velocity));
            packet.poses[i].tracking_result = poses[i].eTrackingResult;
            packet.poses[i].pose_valid = poses[i].bPoseIsValid;
            packet.poses[i].connected = poses[i].bDeviceIsConnected;
        }
        sendto(socket_, &packet, sizeof(packet), 0, reinterpret_cast<sockaddr*>(&destination_),
               sizeof(destination_));
    }

    void ReceiveOutput() {
        union Incoming {
            sb::OutputPacket pose;
            sb::PropertyPacket property;
            sb::HiddenDevicesPacket hidden;
        } incoming{};
        ssize_t received = 0;
        while ((received = recv(socket_, &incoming, sizeof(incoming), 0)) > 0) {
            if (incoming.pose.header.magic != sb::kMagic ||
                incoming.pose.header.version != sb::kVersion) continue;
            if (incoming.pose.header.kind == sb::kOutputPose &&
                received == static_cast<ssize_t>(sizeof(sb::OutputPacket)) &&
                incoming.pose.tracker_slot < trackers_.size()) {
                HostHeard();
                trackers_[incoming.pose.tracker_slot]->Submit(incoming.pose.pose);
            } else if (incoming.pose.header.kind == sb::kOutputProperty &&
                       received == static_cast<ssize_t>(sizeof(sb::PropertyPacket)) &&
                       incoming.property.tracker_slot < trackers_.size()) {
                HostHeard();
                trackers_[incoming.property.tracker_slot]->ApplyProperty(incoming.property);
            } else if (incoming.pose.header.kind == sb::kHiddenDevices &&
                       received == static_cast<ssize_t>(sizeof(sb::HiddenDevicesPacket))) {
                HostHeard();
                ApplyHidden(incoming.hidden);
            }
        }
    }

    void HostHeard() {
        last_host_packet_ = Clock::now();
        if (host_live_) return;
        host_live_ = true;
        vr::VRDriverLog()->Log("Standable estimator host connected");
    }

    // Only physical generic trackers may be hidden; never the HMD, controllers, or our
    // own proxies, whatever the host reports.
    void ApplyHidden(const sb::HiddenDevicesPacket& packet) {
        for (uint32_t i = 0; i < sb::kMaxDevices; ++i) {
            bool hide = packet.hidden[i] != 0 && !IsBridgeTracker(i);
            if (hide) {
                const auto container = vr::VRProperties()->TrackedDeviceToPropertyContainer(i);
                vr::ETrackedPropertyError error{};
                hide = vr::VRProperties()->GetInt32Property(container, vr::Prop_DeviceClass_Int32, &error) ==
                       vr::TrackedDeviceClass_GenericTracker;
            }
            SetHidden(i, hide);
        }
    }

    void SetHidden(uint32_t device, bool hide) {
        if (pose_hook::hidden[device].exchange(hide) == hide) return;
        const auto container = vr::VRProperties()->TrackedDeviceToPropertyContainer(device);
        vr::ETrackedPropertyError error{};
        const std::string serial = vr::VRProperties()->GetStringProperty(
            container, vr::Prop_SerialNumber_String, &error);
        const std::string message = std::string(hide ? "Hiding" : "Restoring") +
            " linked tracker " + serial + " (index " + std::to_string(device) + ")";
        vr::VRDriverLog()->Log(message.c_str());
    }

    void SuperviseHost() {
        const auto now = Clock::now();
        if (host_live_ && now - last_host_packet_ > kHostTimeout) {
            // A dead or stalled host must never leave frozen proxies or hidden real trackers.
            host_live_ = false;
            for (auto& tracker : trackers_) {
                if (tracker) tracker->MarkLost();
            }
            for (uint32_t i = 0; i < sb::kMaxDevices; ++i) SetHidden(i, false);
            vr::VRDriverLog()->Log("Standable estimator host stopped responding; proxies disconnected");
        }
        const auto silent_since = last_host_packet_ > init_time_ ? last_host_packet_ : init_time_;
        if (!host_live_ && now - silent_since > kRespawnAfter && now - last_spawn_ > kRespawnInterval) {
            last_spawn_ = now;
            SpawnHost();
        }
        if (!hook_reported_ && now - init_time_ > std::chrono::seconds(30)) {
            hook_reported_ = true;
            uint32_t foreign = 0;
            for (uint32_t i = 0; i < sb::kMaxDevices; ++i) {
                if (!IsBridgeTracker(i)) foreign += pose_hook::updates[i].load();
            }
            const std::string message = "Pose hook observed " + std::to_string(foreign) +
                " pose updates from other drivers in 30 s";
            vr::VRDriverLog()->Log(message.c_str());
        }
    }

    void SendDeviceMetadata() {
        sb::MetadataPacket packet{};
        packet.header = {sb::kMagic, sb::kVersion, sb::kDeviceMetadata, sequence_};
        for (uint32_t i = 0; i < sb::kTrackerCount; ++i) {
            packet.tracker_object_ids[i] = trackers_[i]
                ? trackers_[i]->ObjectId() : vr::k_unTrackedDeviceIndexInvalid;
        }
        for (uint32_t i = 0; i < sb::kMaxDevices; ++i) {
            if (IsBridgeTracker(i)) continue;
            const auto container = vr::VRProperties()->TrackedDeviceToPropertyContainer(i);
            vr::ETrackedPropertyError error{};
            packet.devices[i].device_class = vr::VRProperties()->GetInt32Property(
                container, vr::Prop_DeviceClass_Int32, &error);
            packet.devices[i].controller_role = vr::VRProperties()->GetInt32Property(
                container, vr::Prop_ControllerRoleHint_Int32, &error);
            vr::VRProperties()->GetStringProperty(container, vr::Prop_SerialNumber_String,
                                                  packet.devices[i].serial,
                                                  sizeof(packet.devices[i].serial), &error);
            vr::VRProperties()->GetStringProperty(container, vr::Prop_TrackingSystemName_String,
                                                  packet.devices[i].tracking_system,
                                                  sizeof(packet.devices[i].tracking_system), &error);
            vr::VRProperties()->GetStringProperty(container, vr::Prop_ControllerType_String,
                                                  packet.devices[i].controller_type,
                                                  sizeof(packet.devices[i].controller_type), &error);
        }
        sendto(socket_, &packet, sizeof(packet), 0, reinterpret_cast<sockaddr*>(&destination_),
               sizeof(destination_));
    }

    int socket_ = -1;
    sockaddr_in destination_{};
    uint32_t sequence_ = 0;
    Clock::time_point init_time_{};
    Clock::time_point last_spawn_{};
    Clock::time_point last_host_packet_{};
    bool host_live_ = false;
    bool hook_reported_ = false;
    std::array<std::unique_ptr<Tracker>, sb::kTrackerCount> trackers_{};
};

static Provider g_provider;

extern "C" __attribute__((visibility("default"))) void* HmdDriverFactory(const char* name, int* error) {
    if (name && std::strcmp(name, vr::IServerTrackedDeviceProvider_Version) == 0) {
        return &g_provider;
    }
    if (error) *error = vr::VRInitError_Init_InterfaceNotFound;
    return nullptr;
}
