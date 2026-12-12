#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <openvr_driver.h>
#include "bridge_protocol.hpp"

namespace sb = standable_bridge;

static void log_line(const char* message) {
    DWORD written = 0;
    static HANDLE file = CreateFileA("Z:\\tmp\\standable-probe-win.log", FILE_APPEND_DATA,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, message, static_cast<DWORD>(lstrlenA(message)), &written, nullptr);
        WriteFile(file, "\r\n", 2, &written, nullptr);
    }
}

static void log_win32_error(const char* prefix, DWORD error) {
    char digits[16];
    int pos = 15;
    digits[pos] = '\0';
    do {
        digits[--pos] = static_cast<char>('0' + error % 10);
        error /= 10;
    } while (error && pos > 0);
    log_line(prefix);
    log_line(digits + pos);
}

class ProbeServerHost final : public vr::IVRServerDriverHost {
public:
    ProbeServerHost() {
        InitializeCriticalSection(&event_lock_);
        InitializeCriticalSection(&receive_lock_);
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        u_long nonblocking = 1;
        ioctlsocket(socket_, FIONBIO, &nonblocking);
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(sb::kInputPort);
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(socket_, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR) {
            log_win32_error("bridge bind failed", WSAGetLastError());
        }
        destination_.sin_family = AF_INET;
        destination_.sin_port = htons(sb::kOutputPort);
        destination_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    ~ProbeServerHost() {
        if (socket_ != INVALID_SOCKET) closesocket(socket_);
        WSACleanup();
        DeleteCriticalSection(&receive_lock_);
        DeleteCriticalSection(&event_lock_);
    }
    bool TrackedDeviceAdded(const char* serial, vr::ETrackedDeviceClass,
                            vr::ITrackedDeviceServerDriver* driver) override {
        log_line("TrackedDeviceAdded:");
        log_line(serial ? serial : "<null>");
        if (!driver) return false;
        if (next_tracker_slot_ >= sb::kTrackerCount) return false;
        const uint32_t slot = next_tracker_slot_++;
        uint32_t index = slot + 1;
        if (have_metadata_ &&
            latest_metadata_.tracker_object_ids[slot] < sb::kMaxDevices) {
            index = latest_metadata_.tracker_object_ids[slot];
        }
        tracker_slots_by_device_[index] = static_cast<int32_t>(slot);
        const vr::EVRInitError result = driver->Activate(index);
        log_win32_error("device Activate returned", static_cast<DWORD>(result));
        return result == vr::VRInitError_None;
    }
    void TrackedDevicePoseUpdated(uint32_t device, const vr::DriverPose_t& pose, uint32_t) override {
        const int32_t slot = TrackerSlot(device);
        if (slot < 0) {
            // A replayed physical pose that made it through Standable's detour.
            if (device < sb::kMaxDevices) {
                observed_[device].seen = true;
                observed_[device].valid = pose.poseIsValid;
                observed_[device].connected = pose.deviceIsConnected;
            }
            return;
        }
        sb::OutputPacket packet{};
        packet.header = {sb::kMagic, sb::kVersion, sb::kOutputPose, sequence_++};
        packet.tracker_slot = static_cast<uint32_t>(slot);
        auto& out = packet.pose;
        out.pose_time_offset = pose.poseTimeOffset;
        const double world_rotation[] = {pose.qWorldFromDriverRotation.w, pose.qWorldFromDriverRotation.x,
                                         pose.qWorldFromDriverRotation.y, pose.qWorldFromDriverRotation.z};
        std::memcpy(out.world_from_driver_rotation, world_rotation, sizeof(world_rotation));
        std::memcpy(out.world_from_driver_translation, pose.vecWorldFromDriverTranslation,
                    sizeof(out.world_from_driver_translation));
        const double head_rotation[] = {pose.qDriverFromHeadRotation.w, pose.qDriverFromHeadRotation.x,
                                        pose.qDriverFromHeadRotation.y, pose.qDriverFromHeadRotation.z};
        std::memcpy(out.driver_from_head_rotation, head_rotation, sizeof(head_rotation));
        std::memcpy(out.driver_from_head_translation, pose.vecDriverFromHeadTranslation,
                    sizeof(out.driver_from_head_translation));
        std::memcpy(out.position, pose.vecPosition, sizeof(out.position));
        std::memcpy(out.velocity, pose.vecVelocity, sizeof(out.velocity));
        std::memcpy(out.acceleration, pose.vecAcceleration, sizeof(out.acceleration));
        const double rotation[] = {pose.qRotation.w, pose.qRotation.x, pose.qRotation.y, pose.qRotation.z};
        std::memcpy(out.rotation, rotation, sizeof(rotation));
        std::memcpy(out.angular_velocity, pose.vecAngularVelocity, sizeof(out.angular_velocity));
        std::memcpy(out.angular_acceleration, pose.vecAngularAcceleration, sizeof(out.angular_acceleration));
        out.tracking_result = pose.result;
        out.pose_valid = pose.poseIsValid;
        out.will_drift_in_yaw = pose.willDriftInYaw;
        out.should_apply_head_model = pose.shouldApplyHeadModel;
        out.connected = pose.deviceIsConnected;
        sendto(socket_, reinterpret_cast<const char*>(&packet), sizeof(packet), 0,
               reinterpret_cast<sockaddr*>(&destination_), sizeof(destination_));
    }
    void VsyncEvent(double) override { log_line("VsyncEvent"); }
    void VendorSpecificEvent(uint32_t, vr::EVREventType, const vr::VREvent_Data_t&, double) override {
        log_line("VendorSpecificEvent");
    }
    bool IsExiting() override { return false; }
    bool PollNextEvent(vr::VREvent_t* event, uint32_t event_size) override {
        if (!event || event_size < sizeof(vr::VREvent_t)) return false;
        ReceiveIncoming();
        EnterCriticalSection(&event_lock_);
        if (event_head_ == event_tail_) {
            LeaveCriticalSection(&event_lock_);
            return false;
        }
        *event = events_[event_head_];
        event_head_ = (event_head_ + 1) % kEventCapacity;
        LeaveCriticalSection(&event_lock_);
        return true;
    }
    void GetRawTrackedDevicePoses(float, vr::TrackedDevicePose_t* poses, uint32_t count) override {
        ReceiveIncoming();
        const ULONGLONG now = GetTickCount64();
        if (now - last_property_resend_tick_ >= 2000) {
            ResendTrackerProperties();
            last_property_resend_tick_ = now;
        }
        if (!poses) return;
        std::memset(poses, 0, sizeof(*poses) * count);
        if (have_input_) {
            const uint32_t limit = count < sb::kMaxDevices ? count : sb::kMaxDevices;
            for (uint32_t i = 0; i < limit; ++i) {
                const auto& in = latest_input_.poses[i];
                std::memcpy(poses[i].mDeviceToAbsoluteTracking.m, in.matrix, sizeof(in.matrix));
                std::memcpy(poses[i].vVelocity.v, in.velocity, sizeof(in.velocity));
                std::memcpy(poses[i].vAngularVelocity.v, in.angular_velocity,
                            sizeof(in.angular_velocity));
                poses[i].eTrackingResult = static_cast<vr::ETrackingResult>(in.tracking_result);
                poses[i].bPoseIsValid = in.pose_valid != 0;
                poses[i].bDeviceIsConnected = in.connected != 0;
            }
        }
    }
    bool WaitForBridge(ULONGLONG timeout_ms) {
        const ULONGLONG deadline = GetTickCount64() + timeout_ms;
        while (GetTickCount64() < deadline) {
            ReceiveIncoming();
            if (have_input_ && have_metadata_) return true;
            Sleep(10);
        }
        return have_input_ && have_metadata_;
    }
private:
    void ReceiveIncoming() {
        EnterCriticalSection(&receive_lock_);
        union Incoming {
            sb::InputPacket input;
            sb::MetadataPacket metadata;
        } incoming{};
        int received = 0;
        while ((received = recv(socket_, reinterpret_cast<char*>(&incoming), sizeof(incoming), 0)) > 0) {
            if (incoming.input.header.magic != sb::kMagic ||
                incoming.input.header.version != sb::kVersion) continue;
            if (incoming.input.header.kind == sb::kInputPoses &&
                received == static_cast<int>(sizeof(sb::InputPacket))) {
                latest_input_ = incoming.input;
                have_input_ = true;
                last_input_tick_ = GetTickCount64();
                UpdateDeviceEvents();
            } else if (incoming.input.header.kind == sb::kDeviceMetadata &&
                       received == static_cast<int>(sizeof(sb::MetadataPacket))) {
                latest_metadata_ = incoming.metadata;
                have_metadata_ = true;
                UpdateDeviceEvents();
            }
        }
        LeaveCriticalSection(&receive_lock_);
    }
    void UpdateDeviceEvents() {
        if (!have_input_ || !have_metadata_) return;
        for (uint32_t i = 0; i < sb::kMaxDevices; ++i) {
            const char* serial = latest_metadata_.devices[i].serial;
            const bool identity_changed = std::strncmp(announced_serial_[i], serial,
                                                       sizeof(announced_serial_[i])) != 0;
            const bool active = latest_metadata_.devices[i].serial[0] != '\0' &&
                                latest_input_.poses[i].connected != 0;
            if (identity_changed && announced_active_[i]) {
                PushDeviceEvent(vr::VREvent_TrackedDeviceDeactivated, i);
                announced_active_[i] = false;
            }
            if (identity_changed) {
                std::strncpy(announced_serial_[i], serial, sizeof(announced_serial_[i]) - 1);
                announced_serial_[i][sizeof(announced_serial_[i]) - 1] = '\0';
            }
            if (active == announced_active_[i]) continue;
            announced_active_[i] = active;
            PushDeviceEvent(active ? vr::VREvent_TrackedDeviceActivated
                                   : vr::VREvent_TrackedDeviceDeactivated, i);
        }
    }
    void PushDeviceEvent(vr::EVREventType type, uint32_t device) {
        vr::VREvent_t event{};
        event.eventType = type;
        event.trackedDeviceIndex = device;
        EnterCriticalSection(&event_lock_);
        const uint32_t next = (event_tail_ + 1) % kEventCapacity;
        if (next != event_head_) {
            events_[event_tail_] = event;
            event_tail_ = next;
        }
        LeaveCriticalSection(&event_lock_);
    }
public:
    void RequestRestart(const char*, const char*, const char*, const char*) override {
        log_line("RequestRestart");
    }
    uint32_t GetFrameTimings(vr::Compositor_FrameTiming*, uint32_t) override { return 0; }
    void SetDisplayEyeToHead(uint32_t, const vr::HmdMatrix34_t&, const vr::HmdMatrix34_t&) override {}
    void SetDisplayProjectionRaw(uint32_t, const vr::HmdRect2_t&, const vr::HmdRect2_t&) override {}
    void SetRecommendedRenderTargetSize(uint32_t, uint32_t, uint32_t) override {}
    bool BridgeExpired() const {
        return have_input_ && GetTickCount64() - last_input_tick_ > 15000;
    }
    // On Windows, Standable's MinHook detour on TrackedDevicePoseUpdated sees every
    // driver's poses and hides physical trackers it has linked to a proxy. Here it only
    // sees this stand-in host, so replay each physical device's pose through the hooked
    // function: anything that does not arrive connected and as valid as it was sent is
    // being hidden, and the native driver hides it in the real vrserver. Sent every frame,
    // so the packet also serves as the host's heartbeat.
    void ReportHiddenDevices() {
        sb::HiddenDevicesPacket packet{};
        packet.header = {sb::kMagic, sb::kVersion, sb::kHiddenDevices, sequence_++};
        if (have_input_ && have_metadata_) {
            vr::IVRServerDriverHost* volatile host = this;
            for (uint32_t i = 0; i < sb::kMaxDevices; ++i) {
                const auto& in = latest_input_.poses[i];
                bool hide = false;
                if (TrackerSlot(i) < 0 && latest_metadata_.devices[i].serial[0] != '\0' && in.connected) {
                    const vr::DriverPose_t pose = ToDriverPose(in);
                    observed_[i] = {};
                    host->TrackedDevicePoseUpdated(i, pose, sizeof(pose));
                    hide = !observed_[i].seen || !observed_[i].connected ||
                           (in.pose_valid && !observed_[i].valid);
                }
                packet.hidden[i] = hide;
                if (hide != reported_hidden_[i]) {
                    reported_hidden_[i] = hide;
                    char line[160]{};
                    wsprintfA(line, "hide: index=%u serial=%s %s (seen=%d connected=%d valid=%d)", i,
                              latest_metadata_.devices[i].serial, hide ? "hidden" : "visible",
                              observed_[i].seen, observed_[i].connected, observed_[i].valid);
                    log_line(line);
                }
            }
        }
        sendto(socket_, reinterpret_cast<const char*>(&packet), sizeof(packet), 0,
               reinterpret_cast<sockaddr*>(&destination_), sizeof(destination_));
    }
    const sb::DeviceMetadata* Metadata(uint32_t index) const {
        return have_metadata_ && index < sb::kMaxDevices ? &latest_metadata_.devices[index] : nullptr;
    }
    void SendTrackerProperty(uint32_t slot, const vr::PropertyWrite_t& write) {
        if (slot >= sb::kTrackerCount || write.unBufferSize > sb::kMaxPropertyBytes) return;
        sb::PropertyPacket packet{};
        packet.tracker_slot = slot;
        packet.property = write.prop;
        packet.write_type = write.writeType;
        packet.set_error = write.eSetError;
        packet.tag = write.unTag;
        packet.data_size = write.unBufferSize;
        if (write.pvBuffer && write.unBufferSize) {
            std::memcpy(packet.data, write.pvBuffer, write.unBufferSize);
        }
        auto& cache = property_cache_[slot];
        for (auto& entry : cache) {
            if (entry.valid && entry.packet.property == packet.property) {
                const auto old_header = entry.packet.header;
                entry.packet.header = {};
                const bool unchanged = std::memcmp(&entry.packet, &packet, sizeof(packet)) == 0;
                entry.packet.header = old_header;
                if (unchanged) return;
                entry.packet = packet;
                packet.header = {sb::kMagic, sb::kVersion, sb::kOutputProperty, sequence_++};
                entry.packet.header = packet.header;
                Send(packet);
                return;
            }
        }
        for (auto& entry : cache) {
            if (!entry.valid) {
                entry.valid = true;
                entry.packet = packet;
                packet.header = {sb::kMagic, sb::kVersion, sb::kOutputProperty, sequence_++};
                entry.packet.header = packet.header;
                Send(packet);
                return;
            }
        }
        // An unusually property-heavy device still gets forwarded even if the diagnostic cache is full.
        packet.header = {sb::kMagic, sb::kVersion, sb::kOutputProperty, sequence_++};
        Send(packet);
    }
    int32_t TrackerSlot(uint32_t index) const {
        return index < sb::kMaxDevices ? tracker_slots_by_device_[index] : -1;
    }
private:
    void ResendTrackerProperties() {
        for (auto& tracker : property_cache_) {
            for (auto& entry : tracker) {
                if (!entry.valid) continue;
                entry.packet.header = {sb::kMagic, sb::kVersion, sb::kOutputProperty, sequence_++};
                sendto(socket_, reinterpret_cast<const char*>(&entry.packet), sizeof(entry.packet), 0,
                       reinterpret_cast<sockaddr*>(&destination_), sizeof(destination_));
            }
        }
    }
    void Send(const sb::PropertyPacket& packet) {
        if (packet.property == vr::Prop_TrackingSystemName_String ||
            packet.property == vr::Prop_ModelNumber_String ||
            packet.property == vr::Prop_RenderModelName_String ||
            packet.property == vr::Prop_ManufacturerName_String ||
            packet.property == vr::Prop_DeviceClass_Int32 ||
            packet.property == vr::Prop_ResourceRoot_String ||
            packet.property == vr::Prop_RegisteredDeviceType_String ||
            packet.property == vr::Prop_InputProfilePath_String ||
            packet.property == vr::Prop_ControllerRoleHint_Int32) {
            char line[768]{};
            if (packet.write_type == vr::PropertyWrite_Set &&
                packet.tag == vr::k_unStringPropertyTag && packet.data_size) {
                char value[sb::kMaxPropertyBytes + 1]{};
                std::memcpy(value, packet.data, packet.data_size);
                wsprintfA(line, "tracker property: slot=%u prop=%d string=%s",
                          packet.tracker_slot, packet.property, value);
            } else if (packet.write_type == vr::PropertyWrite_Set &&
                       packet.tag == vr::k_unInt32PropertyTag &&
                       packet.data_size == sizeof(std::int32_t)) {
                std::int32_t value = 0;
                std::memcpy(&value, packet.data, sizeof(value));
                wsprintfA(line, "tracker property: slot=%u prop=%d int=%d",
                          packet.tracker_slot, packet.property, value);
            } else {
                wsprintfA(line, "tracker property: slot=%u prop=%d write=%d tag=%u size=%u",
                          packet.tracker_slot, packet.property, packet.write_type,
                          packet.tag, packet.data_size);
            }
            log_line(line);
        }
        sendto(socket_, reinterpret_cast<const char*>(&packet), sizeof(packet), 0,
               reinterpret_cast<sockaddr*>(&destination_), sizeof(destination_));
    }
    static vr::DriverPose_t ToDriverPose(const sb::InputPose& in) {
        vr::DriverPose_t pose{};
        pose.qWorldFromDriverRotation.w = 1.0;
        pose.qDriverFromHeadRotation.w = 1.0;
        const float* m = in.matrix;
        for (int i = 0; i < 3; ++i) {
            pose.vecPosition[i] = m[i * 4 + 3];
            pose.vecVelocity[i] = in.velocity[i];
            pose.vecAngularVelocity[i] = in.angular_velocity[i];
        }
        // Rotation from the row-major 3x4 tracking matrix.
        const double trace = m[0] + m[5] + m[10];
        auto& q = pose.qRotation;
        if (trace > 0) {
            const double s = 0.5 / std::sqrt(trace + 1.0);
            q = {0.25 / s, (m[9] - m[6]) * s, (m[2] - m[8]) * s, (m[4] - m[1]) * s};
        } else if (m[0] > m[5] && m[0] > m[10]) {
            const double s = 2.0 * std::sqrt(1.0 + m[0] - m[5] - m[10]);
            q = {(m[9] - m[6]) / s, 0.25 * s, (m[1] + m[4]) / s, (m[2] + m[8]) / s};
        } else if (m[5] > m[10]) {
            const double s = 2.0 * std::sqrt(1.0 + m[5] - m[0] - m[10]);
            q = {(m[2] - m[8]) / s, (m[1] + m[4]) / s, 0.25 * s, (m[6] + m[9]) / s};
        } else {
            const double s = 2.0 * std::sqrt(1.0 + m[10] - m[0] - m[5]);
            q = {(m[4] - m[1]) / s, (m[2] + m[8]) / s, (m[6] + m[9]) / s, 0.25 * s};
        }
        pose.result = static_cast<vr::ETrackingResult>(in.tracking_result);
        pose.poseIsValid = in.pose_valid != 0;
        pose.deviceIsConnected = in.connected != 0;
        return pose;
    }
    struct Observation {
        bool seen = false;
        bool valid = false;
        bool connected = false;
    };
    Observation observed_[sb::kMaxDevices]{};
    bool reported_hidden_[sb::kMaxDevices]{};
    struct CachedProperty {
        bool valid = false;
        sb::PropertyPacket packet{};
    };
    uint32_t next_tracker_slot_ = 0;
    int32_t tracker_slots_by_device_[sb::kMaxDevices] = {
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1
    };
    SOCKET socket_ = INVALID_SOCKET;
    sockaddr_in destination_{};
    uint32_t sequence_ = 0;
    sb::InputPacket latest_input_{};
    sb::MetadataPacket latest_metadata_{};
    bool have_input_ = false;
    bool have_metadata_ = false;
    ULONGLONG last_input_tick_ = 0;
    ULONGLONG last_property_resend_tick_ = 0;
    bool announced_active_[sb::kMaxDevices]{};
    char announced_serial_[sb::kMaxDevices][64]{};
    static constexpr uint32_t kEventCapacity = 128;
    vr::VREvent_t events_[kEventCapacity]{};
    uint32_t event_head_ = 0;
    uint32_t event_tail_ = 0;
    CRITICAL_SECTION event_lock_{};
    CRITICAL_SECTION receive_lock_{};
    CachedProperty property_cache_[sb::kTrackerCount][64]{};
};

class ProbeSettings final : public vr::IVRSettings {
public:
    const char* GetSettingsErrorNameFromEnum(vr::EVRSettingsError) override { return "probe"; }
    void SetBool(const char* s, const char* k, bool, vr::EVRSettingsError* e) override { access("SetBool", s, k, e); }
    void SetInt32(const char* s, const char* k, int32_t, vr::EVRSettingsError* e) override { access("SetInt32", s, k, e); }
    void SetFloat(const char* s, const char* k, float, vr::EVRSettingsError* e) override { access("SetFloat", s, k, e); }
    void SetString(const char* s, const char* k, const char*, vr::EVRSettingsError* e) override { access("SetString", s, k, e); }
    bool GetBool(const char* s, const char* k, vr::EVRSettingsError* e) override { access("GetBool", s, k, e); return false; }
    int32_t GetInt32(const char* s, const char* k, vr::EVRSettingsError* e) override { access("GetInt32", s, k, e); return 0; }
    float GetFloat(const char* s, const char* k, vr::EVRSettingsError* e) override { access("GetFloat", s, k, e); return 0.0f; }
    void GetString(const char* s, const char* k, char* value, uint32_t len, vr::EVRSettingsError* e) override {
        access("GetString", s, k, e);
        if (value && len) value[0] = '\0';
    }
    void RemoveSection(const char* s, vr::EVRSettingsError* e) override { access("RemoveSection", s, nullptr, e); }
    void RemoveKeyInSection(const char* s, const char* k, vr::EVRSettingsError* e) override { access("RemoveKey", s, k, e); }
private:
    static void access(const char* op, const char* section, const char* key, vr::EVRSettingsError* error) {
        log_line(op);
        log_line(section ? section : "<null section>");
        if (key) log_line(key);
        if (error) *error = vr::VRSettingsError_None;
    }
};

class ProbeProperties final : public vr::IVRProperties {
public:
    explicit ProbeProperties(ProbeServerHost* host) : host_(host) {}
    vr::ETrackedPropertyError ReadPropertyBatch(vr::PropertyContainerHandle_t container,
                                                 vr::PropertyRead_t* batch,
                                                 uint32_t count) override {
        const uint32_t index = container ? static_cast<uint32_t>(container - 1) : 0xffffffffu;
        for (uint32_t i = 0; batch && i < count; ++i) {
            const sb::DeviceMetadata* metadata = host_->Metadata(index);
            if (metadata && batch[i].prop == vr::Prop_DeviceClass_Int32) {
                SetValue(batch[i], metadata->device_class, vr::k_unInt32PropertyTag);
            } else if (metadata && batch[i].prop == vr::Prop_ControllerRoleHint_Int32) {
                SetValue(batch[i], metadata->controller_role, vr::k_unInt32PropertyTag);
            } else if (metadata && batch[i].prop == vr::Prop_TrackingSystemName_String) {
                SetString(batch[i], metadata->tracking_system);
            } else if (metadata && batch[i].prop == vr::Prop_SerialNumber_String) {
                SetString(batch[i], metadata->serial);
            } else if (metadata && batch[i].prop == vr::Prop_ControllerType_String) {
                SetString(batch[i], metadata->controller_type);
            } else if (batch[i].prop == vr::Prop_DeviceClass_Int32) {
                int32_t value = vr::TrackedDeviceClass_Invalid;
                if (index == 0) value = vr::TrackedDeviceClass_HMD;
                else if (index == 9 || index == 10) value = vr::TrackedDeviceClass_TrackingReference;
                else if (index == 11 || index == 12) value = vr::TrackedDeviceClass_Controller;
                SetValue(batch[i], value, vr::k_unInt32PropertyTag);
            } else if (batch[i].prop == vr::Prop_ControllerRoleHint_Int32) {
                int32_t value = vr::TrackedControllerRole_Invalid;
                if (index == 11) value = vr::TrackedControllerRole_RightHand;
                else if (index == 12) value = vr::TrackedControllerRole_LeftHand;
                SetValue(batch[i], value, vr::k_unInt32PropertyTag);
            } else if (batch[i].prop == vr::Prop_TrackingSystemName_String) {
                SetString(batch[i], "lighthouse");
            } else if (batch[i].prop == vr::Prop_SerialNumber_String) {
                static constexpr const char* serials[] = {
                    // Placeholders used only until native metadata arrives.
                    "PLACEHOLDER-HMD", "", "", "", "", "", "", "", "",
                    "PLACEHOLDER-BASE-1", "PLACEHOLDER-BASE-2",
                    "PLACEHOLDER-RIGHT", "PLACEHOLDER-LEFT"
                };
                SetString(batch[i], index < sizeof(serials) / sizeof(serials[0]) ? serials[index] : "");
            } else if (batch[i].prop == vr::Prop_ControllerType_String && (index == 11 || index == 12)) {
                SetString(batch[i], "knuckles");
            } else {
                batch[i].unRequiredBufferSize = 0;
                batch[i].eError = vr::TrackedProp_UnknownProperty;
            }
        }
        return vr::TrackedProp_Success;
    }
    vr::ETrackedPropertyError WritePropertyBatch(vr::PropertyContainerHandle_t container,
                                                  vr::PropertyWrite_t* batch, uint32_t count) override {
        const uint32_t index = container ? static_cast<uint32_t>(container - 1) : 0xffffffffu;
        for (uint32_t i = 0; batch && i < count; ++i) {
            const int32_t slot = host_->TrackerSlot(index);
            if (slot >= 0) {
                host_->SendTrackerProperty(static_cast<uint32_t>(slot), batch[i]);
            }
            batch[i].eError = vr::TrackedProp_Success;
        }
        return vr::TrackedProp_Success;
    }
    const char* GetPropErrorNameFromEnum(vr::ETrackedPropertyError) override { return "probe"; }
    vr::PropertyContainerHandle_t TrackedDeviceToPropertyContainer(vr::TrackedDeviceIndex_t index) override {
        return static_cast<vr::PropertyContainerHandle_t>(index) + 1;
    }
private:
    ProbeServerHost* host_;
    template <typename T>
    static void SetValue(vr::PropertyRead_t& read, const T& value, vr::PropertyTypeTag_t tag) {
        read.unRequiredBufferSize = sizeof(T);
        read.unTag = tag;
        if (!read.pvBuffer || read.unBufferSize < sizeof(T)) {
            read.eError = vr::TrackedProp_BufferTooSmall;
            return;
        }
        std::memcpy(read.pvBuffer, &value, sizeof(T));
        read.eError = vr::TrackedProp_Success;
    }
    static void SetString(vr::PropertyRead_t& read, const char* value) {
        const uint32_t size = static_cast<uint32_t>(std::strlen(value) + 1);
        read.unRequiredBufferSize = size;
        read.unTag = vr::k_unStringPropertyTag;
        if (!read.pvBuffer || read.unBufferSize < size) {
            read.eError = vr::TrackedProp_BufferTooSmall;
            return;
        }
        std::memcpy(read.pvBuffer, value, size);
        read.eError = vr::TrackedProp_Success;
    }
};

class ProbeDriverLog final : public vr::IVRDriverLog {
public:
    void Log(const char* message) override {
        log_line("driver log:");
        log_line(message ? message : "<null>");
    }
};

class ProbeDriverManager final : public vr::IVRDriverManager {
public:
    uint32_t GetDriverCount() const override { return 1; }
    uint32_t GetDriverName(vr::DriverId_t, char* value, uint32_t size) override {
        const char name[] = "standable";
        if (value && size) {
            const uint32_t copy = size < sizeof(name) ? size : sizeof(name);
            std::memcpy(value, name, copy);
            value[size - 1] = '\0';
        }
        return sizeof(name);
    }
    vr::DriverHandle_t GetDriverHandle(const char*) override { return 1; }
    bool IsEnabled(vr::DriverId_t) const override { return true; }
};

class ProbeResources final : public vr::IVRResources {
public:
    uint32_t LoadSharedResource(const char* name, char*, uint32_t) override {
        log_line("LoadSharedResource:");
        log_line(name ? name : "<null>");
        return 0;
    }
    uint32_t GetResourceFullPath(const char* name, const char* type, char* path, uint32_t size) override {
        log_line("GetResourceFullPath:");
        log_line(name ? name : "<null>");
        log_line(type ? type : "<null>");
        if (path && size) path[0] = '\0';
        return 0;
    }
};

class ProbeContext final : public vr::IVRDriverContext {
public:
    ProbeContext() : properties_(&server_host_) {}
    void* GetGenericInterface(const char* version, vr::EVRInitError* error) override {
        log_line("GetGenericInterface:");
        log_line(version ? version : "<null>");
        if (version && std::strcmp(version, vr::IVRServerDriverHost_Version) == 0) {
            if (error) {
                *error = vr::VRInitError_None;
            }
            return &server_host_;
        }
        if (version && std::strcmp(version, vr::IVRSettings_Version) == 0) {
            if (error) *error = vr::VRInitError_None;
            return &settings_;
        }
        if (version && std::strcmp(version, vr::IVRProperties_Version) == 0) {
            if (error) *error = vr::VRInitError_None;
            return &properties_;
        }
        if (version && std::strcmp(version, vr::IVRDriverLog_Version) == 0) {
            if (error) *error = vr::VRInitError_None;
            return &driver_log_;
        }
        if (version && std::strcmp(version, vr::IVRDriverManager_Version) == 0) {
            if (error) *error = vr::VRInitError_None;
            return &driver_manager_;
        }
        if (version && std::strcmp(version, vr::IVRResources_Version) == 0) {
            if (error) *error = vr::VRInitError_None;
            return &resources_;
        }
        if (error) {
            *error = vr::VRInitError_Init_InterfaceNotFound;
        }
        return nullptr;
    }

    vr::DriverHandle_t GetDriverHandle() override {
        log_line("GetDriverHandle");
        return 1;
    }

    bool BridgeExpired() const { return server_host_.BridgeExpired(); }
    void ReportHiddenDevices() { server_host_.ReportHiddenDevices(); }
    bool WaitForBridge(ULONGLONG timeout_ms) { return server_host_.WaitForBridge(timeout_ms); }

private:
    ProbeServerHost server_host_;
    ProbeSettings settings_;
    ProbeProperties properties_;
    ProbeDriverLog driver_log_;
    ProbeDriverManager driver_manager_;
    ProbeResources resources_;
};

using HmdDriverFactory = void* (*)(const char*, int*);

int wmain(int argc, wchar_t** argv) {
    log_line("probe: entered main");
    wchar_t api_directory[32768]{};
    wchar_t driver_dll[32768]{};
    if (argc == 3) {
        lstrcpynW(api_directory, argv[1], 32768);
        lstrcpynW(driver_dll, argv[2], 32768);
    } else {
        GetEnvironmentVariableW(L"STANDABLE_STEAM_API_DIR", api_directory, 32768);
        GetEnvironmentVariableW(L"STANDABLE_DRIVER_DLL", driver_dll, 32768);
    }
    if (!api_directory[0] || !driver_dll[0]) {
        log_line("missing STANDABLE_STEAM_API_DIR or STANDABLE_DRIVER_DLL");
        return 2;
    }

    SetEnvironmentVariableW(L"SteamAppId", L"2370570");
    SetEnvironmentVariableW(L"SteamGameId", L"2370570");
    log_line("probe: setting DLL directory");
    if (!SetDllDirectoryW(api_directory)) {
        log_win32_error("SetDllDirectoryW failed", GetLastError());
        return 3;
    }

    log_line("probe: loading driver DLL");
    HMODULE module = LoadLibraryW(driver_dll);
    if (!module) {
        log_win32_error("LoadLibraryW failed", GetLastError());
        return 4;
    }
    log_line("probe: driver DLL loaded");

    auto factory = reinterpret_cast<HmdDriverFactory>(GetProcAddress(module, "HmdDriverFactory"));
    if (!factory) {
        std::fprintf(stderr, "GetProcAddress failed: %lu\n", GetLastError());
        return 5;
    }

    int factory_error = -1;
    auto* provider = static_cast<vr::IServerTrackedDeviceProvider*>(
        factory("IServerTrackedDeviceProvider_004", &factory_error));
    log_line(provider ? "factory: provider returned" : "factory: null provider");
    if (!provider) {
        return 6;
    }

    const char* const* versions = provider->GetInterfaceVersions();
    if (versions) {
        for (std::size_t i = 0; versions[i] && i < 64; ++i) {
            log_line("driver interface:");
            log_line(versions[i]);
        }
    }

    ProbeContext context;
    if (!context.WaitForBridge(5000)) {
        log_line("bridge metadata timeout before driver init");
        FreeLibrary(module);
        return 7;
    } else {
        log_line("bridge metadata ready before driver init");
    }
    const auto init_error = provider->Init(&context);
    log_win32_error("Init returned", static_cast<DWORD>(init_error));
    if (init_error == vr::VRInitError_None) {
        while (!context.BridgeExpired()) {
            provider->RunFrame();
            context.ReportHiddenDevices();
            Sleep(10);
        }
        TerminateProcess(GetCurrentProcess(), 0);
    }
    FreeLibrary(module);
    return static_cast<int>(init_error);
}
