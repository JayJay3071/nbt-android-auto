// cluster_hud.hpp - the windscreen HUD of a car with an M cluster (nbt_cluster --m-hud, package file cluster-m-hud).
//
// From biofotis/nbt-android-auto, driven on an F10 M5 (2014, M cluster, HUD) from 2026-11-25 to 2026-12-05. On such a
// car the cluster shows no guidance: what is drawn on HUDTerminal 82/00 appears in the windscreen HUD instead. Found
// there (docs/CLUSTER-GUIDANCE.md "M cluster with a HUD"):
//   - The handles exist only once an iDrive route ran in that cluster power cycle (on a fresh boot every text field
//     answers ErrorAck 09; 0x17 and up, the 6WB's set, ErrorAck 07), and they differ per boot: panel 01, picture pair
//     04/05 or 06/07, text fields 0C..12, bar 13. The text fields are always at fixed offsets from the picture
//     (street +8, distance +9, unit +12, bar +15); during iDrive's route it also writes to others (0E 0F 11), and taking
//     those hid the distance (car 2026-11-30). So the layout comes from the picture handle (fromPicture), whether it is
//     learned from iDrive's own drawing, read back from the saved hud.layout or probed from the first text field that
//     answers (fromFirstText).
//   - Distance and unit go together into the unit field ("77 yd"): the distance field shows digits only, and the unit
//     field shows about 5 characters ("4.6 mi" stayed empty, "593 yd" was split): unitField squeezes.
//   - m / ft / yd as the phone's screen rounds them (roundShort), and a step's last distance stays while the phone
//     sends none (Held; the field went blank for a few seconds now and then, car 2026-12-04).
//   - Without an iDrive route the handles never come: nbt_cluster starts a short one itself (the wake route), with the
//     start message of the last route the driver started in iDrive (52/00 fkt C82, saved in hud-wake.hex), its
//     destination moved to about 1 km north of the car (findDest, findCar, relocate), and stops it once the layout is
//     there. Coordinates in those messages are big-endian int32 pairs (longitude, latitude) in 360 / 2^32 degrees.
// No MOST, no files: a PC can test it (test_cluster_hud_host.cpp).
#pragma once
#include "cluster_arrows.hpp"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

namespace chud {

struct Layout { unsigned panel, picA, picB, street, dist, unit, bar; };

const unsigned kMaxHandle = 0x30;   // the probe asks 0x01..0x2F

// the texts and the bar at their fixed offsets from the picture (bar: 0 = picture + 15)
inline bool fromPicture(unsigned panel, unsigned pic, unsigned bar, Layout& l) {
    if (!panel || !pic || pic + 12 >= kMaxHandle) return false;
    l.panel = panel; l.picA = pic; l.picB = pic + 1;
    l.street = pic + 8; l.dist = pic + 9; l.unit = pic + 12; l.bar = bar ? bar : pic + 15;
    return true;
}
// the first text field that answered is the street, 8 above the picture; the panel is 01 (car 2026-11-25)
inline bool fromFirstText(unsigned t0, Layout& l) {
    if (t0 < 9) return false;
    return fromPicture(1, t0 - 8, t0 + 7, l);
}

// the distance and its unit in the one unit field, 5 characters at most: "77 yd", "4.6mi", "12km", "1100"
inline std::string unitField(const std::string& dist, const std::string& unit) {
    if (dist.empty()) return "";
    std::string f = dist + " " + unit;
    if (f.size() > 5) f = dist + unit;
    const size_t point = dist.find('.');
    if (f.size() > 5 && point != std::string::npos) f = dist.substr(0, point) + unit;
    if (f.size() > 5) f = dist;
    return f;
}

// the phone's display units (nav.state unit=): 1 m, 2 / 3 km, 4 / 5 mi (3, 5 with a decimal), 6 ft, 7 yd
inline std::string fromMeters(long long m, int unit) {
    char t[24];
    switch (unit) {
    case 2: snprintf(t, sizeof(t), "%.0f", m / 1000.0); break;
    case 3: snprintf(t, sizeof(t), "%.1f", m / 1000.0); break;
    case 4: snprintf(t, sizeof(t), "%.0f", m / 1609.344); break;
    case 5: snprintf(t, sizeof(t), "%.1f", m / 1609.344); break;
    case 6: snprintf(t, sizeof(t), "%.0f", m * 3.28084); break;
    case 7: snprintf(t, sizeof(t), "%.0f", m * 1.09361); break;
    default: snprintf(t, sizeof(t), "%lld", m); break;
    }
    return t;
}
// m / ft / yd as the phone's screen shows them (car 2026-12-04: "54 yd", "33 yd" from raw metres): steps of 10 below
// 100, of 50 below 500, else of 100; "1,100" is a thousands separator here. Other units unchanged.
inline std::string roundShort(const std::string& in, int unit) {
    std::string d;
    for (size_t i = 0; i < in.size(); ++i) if (in[i] != ',') d += in[i];
    if ((unit != 1 && unit != 6 && unit != 7) || d.empty() || d.find_first_not_of("0123456789") != std::string::npos) return in;
    const long v = atol(d.c_str()), step = v < 100 ? 10 : v < 500 ? 50 : 100;
    char t[24]; snprintf(t, sizeof(t), "%ld", (v + step / 2) / step * step);
    return t;
}
// the distance for the HUD: the phone's text ("0" at times: then from the metres), rounded, "," -> "."
inline std::string distance(const std::string& phoneText, long long metres, int unit) {
    std::string d = phoneText;
    if ((d.empty() || d == "0") && metres > 0) d = fromMeters(metres, unit);
    d = roundShort(d, unit);
    for (size_t i = 0; i < d.size(); ++i) if (d[i] == ',') d[i] = '.';
    return d.size() > 5 ? d.substr(0, 5) : d;
}
// keeps a step's last distance while the phone sends none for it
class Held {
public:
    std::string apply(const std::string& step, const std::string& dist) {
        if (step != step_) { step_ = step; dist_.clear(); }
        if (!dist.empty()) dist_ = dist;
        return dist_;
    }
private:
    std::string step_, dist_;
};
// the HUD shows the start of a long name in big letters and drops the rest: "A / B" -> "A" (car 2026-11-30)
inline std::string beforeSlash(const std::string& road) {
    const size_t p = road.find(" / ");
    return p != std::string::npos && p > 0 ? road.substr(0, p) : road;
}

// The arrow in the HUD picture (w x h from ImageGetSize; the polygon surface answers 0 x 0, its coordinates reach 127):
// centred, 0.63 of the picture less an 8 px margin (car 2026-11-30: larger did not always fit), outlines as the 6WB's.
inline carrow::Style styleMHud(int w, int h) {
    if (w <= 0 || h <= 0) w = h = 128;
    const double side = ((w < h ? w : h) - 16) * 0.63;
    carrow::Style s = { w / 2.0 - side / 2, h / 2.0 - side / 2, w / 2.0 + side / 2, h / 2.0 + side / 2,
                        side / 100.0, 1.0, 8, 1.0, false };
    return s;
}

// ---- the wake route's destination --------------------------------------------------------------------------------
inline int32_t rd32(const uint8_t* p) { return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]); }
inline void wr32(uint8_t* p, int32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
const double kSemiDeg = 360.0 / 4294967296.0;
// both parts away from 0 (more than ~0.005 deg): counters and flags in the message are not taken for a place
inline bool plausible(int32_t lon, int32_t lat) { return abs(lon) > 0x10000 && abs(lat) > 0x10000 && fabs(lat * kSemiDeg) <= 85.0; }
// the destination: the coordinate pair that occurs most often (iDrive's start message holds it 3 times)
inline bool findDest(const std::vector<uint8_t>& p, int32_t& lon, int32_t& lat) {
    unsigned best = 1;
    for (size_t i = 0; i + 8 <= p.size(); ++i) {
        const int32_t a = rd32(&p[i]), b = rd32(&p[i + 4]);
        if (!plausible(a, b)) continue;
        unsigned n = 0;
        for (size_t j = 0; j + 8 <= p.size(); ++j) if (rd32(&p[j]) == a && rd32(&p[j + 4]) == b) ++n;
        if (n > best) { best = n; lon = a; lat = b; }
    }
    return best > 1;
}
// the car's position in the nav unit's fkt 243 (layout not documented): the first pair within ~300 km of the saved
// destination, which is the driver's own region
inline bool findCar(const uint8_t* p, size_t n, int32_t dLon, int32_t dLat, int32_t& lon, int32_t& lat, size_t& at) {
    for (size_t i = 0; i + 8 <= n; ++i) {
        const int32_t a = rd32(p + i), b = rd32(p + i + 4);
        if (!plausible(a, b) || (a == dLon && b == dLat)) continue;
        if (fabs((a - dLon) * kSemiDeg) < 5.0 && fabs((b - dLat) * kSemiDeg) < 3.0) { lon = a; lat = b; at = i; return true; }
    }
    return false;
}
// every pair within ~5 km of the destination (the destination, its entry points, its box) moved by the same offset
inline std::vector<uint8_t> relocate(const std::vector<uint8_t>& p, int32_t dLon, int32_t dLat, int32_t toLon, int32_t toLat,
                                     unsigned& moved) {
    std::vector<uint8_t> o(p);
    const int32_t dx = toLon - dLon, dy = toLat - dLat, box = (int32_t)(0.05 / kSemiDeg);
    moved = 0;
    for (size_t i = 0; i + 8 <= o.size();) {
        const int32_t a = rd32(&o[i]), b = rd32(&o[i + 4]);
        if (plausible(a, b) && abs(a - dLon) < box && abs(b - dLat) < box) {
            wr32(&o[i], a + dx); wr32(&o[i + 4], b + dy); ++moved; i += 8;
        } else ++i;
    }
    return o;
}
// about 1 km north of the car
inline int32_t northOf(int32_t lat) { return lat + (int32_t)(0.009 / kSemiDeg); }

}  // namespace chud
