#pragma once

#include <cstdint>

namespace standable_bridge {

constexpr std::uint32_t kMagic = 0x53424c31; // SBL1
constexpr std::uint16_t kVersion = 2;
constexpr std::uint16_t kInputPoses = 1;
constexpr std::uint16_t kOutputPose = 2;
constexpr std::uint16_t kShutdown = 3;
constexpr std::uint16_t kDeviceMetadata = 4;
constexpr std::uint16_t kOutputProperty = 5;
constexpr std::uint16_t kHiddenDevices = 6;
constexpr std::uint16_t kInputPort = 29761;
constexpr std::uint16_t kOutputPort = 29762;
constexpr std::uint32_t kMaxDevices = 64;
constexpr std::uint32_t kTrackerCount = 8;
constexpr std::uint32_t kMaxPropertyBytes = 512;

#pragma pack(push, 1)
struct Header {
    std::uint32_t magic;
    std::uint16_t version;
    std::uint16_t kind;
    std::uint32_t sequence;
};

struct InputPose {
    float matrix[12];
    float velocity[3];
    float angular_velocity[3];
    std::int32_t tracking_result;
    std::uint8_t pose_valid;
    std::uint8_t connected;
    std::uint8_t reserved[2];
};

struct InputPacket {
    Header header;
    InputPose poses[kMaxDevices];
};

struct DeviceMetadata {
    std::int32_t device_class;
    std::int32_t controller_role;
    char serial[64];
    char tracking_system[32];
    char controller_type[64];
};

struct MetadataPacket {
    Header header;
    std::uint32_t tracker_object_ids[kTrackerCount];
    DeviceMetadata devices[kMaxDevices];
};

struct OutputPose {
    double pose_time_offset;
    double world_from_driver_rotation[4];
    double world_from_driver_translation[3];
    double driver_from_head_rotation[4];
    double driver_from_head_translation[3];
    double position[3];
    double velocity[3];
    double acceleration[3];
    double rotation[4];
    double angular_velocity[3];
    double angular_acceleration[3];
    std::int32_t tracking_result;
    std::uint8_t pose_valid;
    std::uint8_t will_drift_in_yaw;
    std::uint8_t should_apply_head_model;
    std::uint8_t connected;
};

struct OutputPacket {
    Header header;
    std::uint32_t tracker_slot;
    OutputPose pose;
};

struct PropertyPacket {
    Header header;
    std::uint32_t tracker_slot;
    std::int32_t property;
    std::int32_t write_type;
    std::int32_t set_error;
    std::uint32_t tag;
    std::uint32_t data_size;
    std::uint8_t data[kMaxPropertyBytes];
};
// Sent by the host every frame; doubles as its liveness heartbeat. A nonzero entry
// means Standable's own pose hook suppressed that native device (a physical tracker
// linked to a proxy), so the native driver should hide it from SteamVR as well.
struct HiddenDevicesPacket {
    Header header;
    std::uint8_t hidden[kMaxDevices];
};
#pragma pack(pop)

} // namespace standable_bridge
