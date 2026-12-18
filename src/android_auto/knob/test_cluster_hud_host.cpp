// Host test of cluster_hud.hpp: the M cluster HUD's layout, texts and wake route (nbt_cluster --m-hud).
//   - layouts seen on the F10 M5: picture 04/05 -> texts 0C 0D 10, bar 13; picture 06/07 in another boot; the first text
//     field that answers gives the same; handles that would run past 0x2F are refused;
//   - the unit field's 5 characters ("77 yd" ok, "4.6 mi" stayed empty, "593 yd" was split on the car);
//   - m / ft / yd rounded as the phone's screen, a "0" from the phone replaced, a step's last distance kept;
//   - the arrow style stays inside the picture; the wake route's destination found and moved next to the car.
//   g++ -std=gnu++0x -Wall -Wextra -I. test_cluster_hud_host.cpp -o /tmp/th && /tmp/th
#include "cluster_hud.hpp"
#include <stdio.h>
#include <string.h>

static int g_fail = 0, g_n = 0;
static void check(bool ok, const char* what) {
    ++g_n;
    if (!ok) { ++g_fail; printf("FAIL: %s\n", what); }
}
static void eq(const std::string& got, const char* want, const char* what) {
    ++g_n;
    if (got != want) { ++g_fail; printf("FAIL: %s: got '%s', want '%s'\n", what, got.c_str(), want); }
}
static void put(std::vector<uint8_t>& b, int32_t lon, int32_t lat) {
    uint8_t x[8]; chud::wr32(x, lon); chud::wr32(x + 4, lat); b.insert(b.end(), x, x + 8);
}
static int32_t deg(double d) { return (int32_t)(d / chud::kSemiDeg); }

int main() {
    chud::Layout l;
    check(chud::fromPicture(1, 0x04, 0x13, l) && l.picB == 0x05 && l.street == 0x0C && l.dist == 0x0D && l.unit == 0x10 &&
          l.bar == 0x13, "picture 04: texts 0C 0D 10, bar 13 (car 2026-11-25)");
    check(chud::fromPicture(1, 0x06, 0, l) && l.street == 0x0E && l.unit == 0x12 && l.bar == 0x15, "picture 06: the same offsets");
    check(chud::fromFirstText(0x0C, l) && l.panel == 1 && l.picA == 0x04 && l.unit == 0x10 && l.bar == 0x13, "first text 0C");
    check(!chud::fromFirstText(0x08, l), "a first text below 09 has no picture under it");
    check(!chud::fromPicture(1, 0x24, 0, l) && !chud::fromPicture(0, 4, 0, l), "past 0x2F or no panel: refused");

    eq(chud::unitField("77", "yd"), "77 yd", "fits");
    eq(chud::unitField("4.6", "mi"), "4.6mi", "no space");
    eq(chud::unitField("593", "yd"), "593yd", "no space");
    eq(chud::unitField("12.5", "km"), "12km", "no decimals");
    eq(chud::unitField("1100", "yd"), "1100", "the number alone");
    eq(chud::unitField("", "m"), "", "no distance, nothing");

    eq(chud::roundShort("54", 7), "50", "yd below 100: steps of 10");
    eq(chud::roundShort("33", 1), "30", "m");
    eq(chud::roundShort("480", 6), "500", "ft below 500: steps of 50");
    eq(chud::roundShort("1,234", 1), "1200", "thousands separator, steps of 100");
    eq(chud::roundShort("4.6", 5), "4.6", "mi unchanged");
    eq(chud::roundShort("12", 2), "12", "km unchanged");
    eq(chud::distance("0", 45, 7), "50", "the phone's 0: from the metres (49 yd)");
    eq(chud::distance("", 1609, 5), "1.0", "empty: from the metres");
    eq(chud::distance("1,5", 0, 3), "1.5", "comma to point");
    eq(chud::distance("123456", 0, 2), "12345", "5 characters");
    {
        chud::Held h;
        eq(h.apply("8|1|A Street", "200"), "200", "held: first");
        eq(h.apply("8|1|A Street", ""), "200", "held: kept while the phone sends none");
        eq(h.apply("7|1|B Street", ""), "", "held: a new step starts empty");
    }
    eq(chud::beforeSlash("Street Rd / Example Rd"), "Street Rd", "before the slash");
    eq(chud::beforeSlash("A66"), "A66", "no slash");

    for (int sz = 0; sz <= 200; sz += 50) {
        const carrow::Style s = chud::styleMHud(sz, sz);
        const std::vector<carrow::Poly> v = carrow::maneuver(8, false, 0, "", s);
        bool inside = !v.empty();
        const int w = sz ? sz : 128;
        for (size_t i = 0; i < v.size(); ++i)
            for (size_t k = 0; k < v[i].p.size(); ++k)
                if (v[i].p[k].x < 8 || v[i].p[k].y < 8 || v[i].p[k].x > w - 8 || v[i].p[k].y > w - 8) inside = false;
        check(inside, "the arrow stays inside the picture");
    }

    {   // a start message: the destination three times, a counter, the entry point 100 m off; the car 27 km away
        const int32_t dLon = deg(8.68), dLat = deg(50.11), cLon = deg(8.40), cLat = deg(49.95);
        std::vector<uint8_t> m; m.push_back(0x81); m.push_back(0x42);
        put(m, dLon, dLat); put(m, 0x10, 0x20); put(m, dLon, dLat); put(m, dLon + deg(0.001), dLat); put(m, dLon, dLat);
        int32_t lon = 0, lat = 0;
        check(chud::findDest(m, lon, lat) && lon == dLon && lat == dLat, "the destination: the pair seen most");
        std::vector<uint8_t> pos; pos.push_back(0); pos.push_back(1); put(pos, cLon, cLat);
        int32_t carLon = 0, carLat = 0; size_t at = 0;
        check(chud::findCar(&pos[0], pos.size(), dLon, dLat, carLon, carLat, at) && carLon == cLon && carLat == cLat && at == 2,
              "the car in fkt 243 at byte 2");
        unsigned moved = 0;
        const std::vector<uint8_t> o = chud::relocate(m, dLon, dLat, carLon, chud::northOf(carLat), moved);
        check(moved == 4, "destination and entry point moved, the counter not");
        check(chud::rd32(&o[2]) == cLon && fabs((chud::rd32(&o[6]) - cLat) * chud::kSemiDeg - 0.009) < 1e-6, "~1 km north of the car");
        check(chud::rd32(&o[10]) == 0x10 && o[0] == 0x81 && o.size() == m.size(), "the rest unchanged");
        std::vector<uint8_t> far; put(far, deg(-70), deg(40));
        check(!chud::findCar(&far[0], far.size(), dLon, dLat, carLon, carLat, at), "a pair far from the destination is not the car");
    }
    printf("%d of %d checks passed\n", g_n - g_fail, g_n);
    return g_fail ? 1 : 0;
}
