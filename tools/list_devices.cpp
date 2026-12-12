#include <openvr.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>

int main(int argc, char** argv) {
    vr::EVRInitError error = vr::VRInitError_None;
    vr::IVRSystem* system = vr::VR_Init(&error, vr::VRApplication_Background);
    if (error != vr::VRInitError_None || !system) {
        std::fprintf(stderr, "VR_Init failed: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(error));
        return 1;
    }
    if (argc == 2 && std::strcmp(argv[1], "--set-roles") == 0) {
        static constexpr const char* names[] = {
            "Hips", "Chest", "Elbow Left", "Elbow Right",
            "Knee Left", "Knee Right", "Foot Left", "Foot Right"
        };
        static constexpr const char* roles[] = {
            "TrackerRole_Waist", "TrackerRole_Chest",
            "TrackerRole_LeftElbow", "TrackerRole_RightElbow",
            "TrackerRole_LeftKnee", "TrackerRole_RightKnee",
            "TrackerRole_LeftFoot", "TrackerRole_RightFoot"
        };
        for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            const std::string device_path = std::string("/devices/standable/") + names[i];
            vr::EVRSettingsError settings_error = vr::VRSettingsError_None;
            vr::VRSettings()->SetString(vr::k_pch_Trackers_Section, device_path.c_str(), roles[i],
                                        &settings_error);
            std::printf("%s = %s (error=%d)\n", device_path.c_str(), roles[i],
                        static_cast<int>(settings_error));
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        vr::VR_Shutdown();
        return 0;
    }
    vr::TrackedDevicePose_t poses[vr::k_unMaxTrackedDeviceCount]{};
    system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0.0f, poses,
                                            vr::k_unMaxTrackedDeviceCount);
    for (uint32_t i = 0; i < vr::k_unMaxTrackedDeviceCount; ++i) {
        const auto device_class = system->GetTrackedDeviceClass(i);
        if (device_class == vr::TrackedDeviceClass_Invalid) continue;
        char serial[256]{};
        char tracking_system[256]{};
        char model[512]{};
        char render_model[512]{};
        char input_profile[512]{};
        char registered_type[512]{};
        vr::ETrackedPropertyError property_error{};
        system->GetStringTrackedDeviceProperty(i, vr::Prop_SerialNumber_String, serial,
                                               sizeof(serial), &property_error);
        system->GetStringTrackedDeviceProperty(i, vr::Prop_TrackingSystemName_String,
                                               tracking_system, sizeof(tracking_system),
                                               &property_error);
        system->GetStringTrackedDeviceProperty(i, vr::Prop_ModelNumber_String, model,
                                               sizeof(model), &property_error);
        system->GetStringTrackedDeviceProperty(i, vr::Prop_RenderModelName_String, render_model,
                                               sizeof(render_model), &property_error);
        system->GetStringTrackedDeviceProperty(i, vr::Prop_InputProfilePath_String, input_profile,
                                               sizeof(input_profile), &property_error);
        system->GetStringTrackedDeviceProperty(i, vr::Prop_RegisteredDeviceType_String,
                                               registered_type, sizeof(registered_type),
                                               &property_error);
        const int role = system->GetInt32TrackedDeviceProperty(
            i, vr::Prop_ControllerRoleHint_Int32, &property_error);
        const auto& matrix = poses[i].mDeviceToAbsoluteTracking;
        std::printf("index=%u class=%d role=%d connected=%d valid=%d result=%d "
                    "pos=(%.3f,%.3f,%.3f) system=%s serial=%s\n"
                    "  rot=[%.3f %.3f %.3f; %.3f %.3f %.3f; %.3f %.3f %.3f]\n"
                    "  model=%s render=%s profile=%s registered=%s\n", i,
                    static_cast<int>(device_class), role,
                    system->IsTrackedDeviceConnected(i), poses[i].bPoseIsValid,
                    static_cast<int>(poses[i].eTrackingResult), matrix.m[0][3], matrix.m[1][3],
                    matrix.m[2][3], tracking_system, serial,
                    matrix.m[0][0], matrix.m[0][1], matrix.m[0][2],
                    matrix.m[1][0], matrix.m[1][1], matrix.m[1][2],
                    matrix.m[2][0], matrix.m[2][1], matrix.m[2][2],
                    model, render_model, input_profile, registered_type);
    }
    vr::VR_Shutdown();
}
