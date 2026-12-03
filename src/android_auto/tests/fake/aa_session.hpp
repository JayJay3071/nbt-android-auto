#ifndef TEST_AA_SESSION_HPP
#define TEST_AA_SESSION_HPP

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <vector>

namespace nbt {

struct LocationFix {
    int32_t lat_e7, lon_e7;
    uint32_t accuracy_e3, rx_ms;
    bool has_altitude, has_speed, has_bearing;
    int32_t altitude_e2, speed_e3, bearing_e6;
    LocationFix() : lat_e7(0), lon_e7(0), accuracy_e3(0), rx_ms(0), has_altitude(false), has_speed(false),
                    has_bearing(false), altitude_e2(0), speed_e3(0), bearing_e6(0) {}
};
struct SatelliteStatus { uint32_t used, rx_ms; };
struct CarSpeedSample { int32_t speed_e3; uint32_t rx_ms; };

// Host capture tests feed the media callbacks directly; the session must not run.
class AASession {
public:
    void setVideoFrameCallback(void (*)(uint32_t, std::vector<uint8_t>&, size_t, size_t, uint64_t, void*), void*) { abort(); }
    void setCodecConfigCallback(void (*)(const uint8_t*, size_t, void*), void*) { abort(); }
    void setNavStatusCallback(void (*)(uint16_t, const uint8_t*, size_t, void*), void*) { abort(); }
    void setMediaStatusCallback(void (*)(uint16_t, const uint8_t*, size_t, void*), void*) { abort(); }
    void setVideoFocusCallback(void (*)(bool, uint32_t, void*), void*) { abort(); }
    void setAudioFrameCallback(void (*)(uint8_t, const uint8_t*, size_t, uint64_t, void*), void*) { abort(); }
    void setAudioStateCallback(void (*)(uint8_t, bool, uint32_t, uint32_t, void*), void*) { abort(); }
    void setDeferredAudioAcks(bool) { abort(); }
    void setDeferredVideoAcks(bool) { abort(); }
    bool start(int) { abort(); }
    void stop() { abort(); }
    bool isActive() const { abort(); }
    bool byeAndWait(uint32_t) { abort(); }
    void postVideoFocus(bool) { abort(); }
    void postAudioConsumed(uint8_t, size_t) { abort(); }
    void postNightMode(bool) { abort(); }
    void postRelativeEvent(unsigned, int) { abort(); }
    void postKeyEvent(unsigned, bool) { abort(); }
    void postVideoConsumed(unsigned) { abort(); }
    void postCarLocation(const LocationFix&) { abort(); }
    void postCarSatellites(const SatelliteStatus&) { abort(); }
    void postCarCompass(int32_t) { abort(); }
    void postCarSpeed(const CarSpeedSample&) { abort(); }
    void postCarGear(int) { abort(); }
    void postCarParkingBrake(bool) { abort(); }
};

} // namespace nbt

#endif
