// cluster_song.hpp - "Show song in cluster / HUD" (iDrive's Advanced page, off by default; package file cluster-song):
// the phone's track in the top line of the cluster's navigation area while no route guidance uses it (nbt_cluster).
//
// From biofotis/nbt-android-auto (car 2026-12-04 / 05, an F10 M5 whose M cluster shows that area in the windscreen HUD):
// a new title shows for kTitleMs, then its artist for kArtistMs, then the line goes. The HUD has only that one text
// line: the artist written into iDrive's other text fields never showed. Only a new track shows it; a pause, a resume or
// the same track again do not. While a guidance has the line the song is not shown, and a track that came meanwhile is
// shown once the line is free again.
// Inputs, all written by others: the track (/fs/ram3/nbt-aa-nowplaying, or nbt-cp-nowplaying with CarPlay: title,
// artist, queue position, one per line), the phone's media state (/fs/ram3/nbt-aa-media, 2 = playing) and the main
// source (nbt_knob's /fs/ram3/nbt-aa-source and nbt-aa-auxsource, as the plugin's "Listen to" tick).
#pragma once
#include <stdlib.h>
#include <string.h>
#include <string>

namespace csong {

enum { kTitleMs = 5000, kArtistMs = 5000 };

// the phone's sound is the car's main source: nbt-aa-source equals nbt-aa-auxsource (00bb when that file is missing;
// aa_entry_plugin.cpp onAaSource does the same)
inline bool phoneIsSource(const std::string& source, const std::string& aux) {
    if (source.empty() || !strncmp(source.c_str(), "none", 4)) return false;
    return strtoul(source.c_str(), 0, 16) == strtoul(aux.empty() ? "00bb" : aux.c_str(), 0, 16);
}

struct Track { std::string title, artist; };

// the now-playing file: title on the first line, artist on the second
inline Track parse(const std::string& text) {
    Track t;
    std::string* field[2] = { &t.title, &t.artist };
    size_t start = 0;
    for (int i = 0; i < 2 && start <= text.size(); ++i) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        *field[i] = text.substr(start, end - start);
        if (!field[i]->empty() && (*field[i])[field[i]->size() - 1] == '\r') field[i]->erase(field[i]->size() - 1);
        start = end + 1;
    }
    return t;
}

// what the line shows over time
class Line {
public:
    enum { kNone = 0, kTitle = 1, kArtist = 2 };
    Line() : since_(-1), artist_(false) {}
    // a reading while the line is free; playing = the phone plays and is the main source. True: a new track starts showing
    bool update(const Track& t, bool playing, long long now) {
        if (!playing || t.title.empty()) return false;
        const std::string key = t.title + '\x01' + t.artist;
        if (key == key_) return false;
        key_ = key; since_ = now; artist_ = !t.artist.empty();
        return true;
    }
    int what(long long now) const {
        if (since_ < 0) return kNone;
        const long long d = now - since_;
        if (d < kTitleMs) return kTitle;
        if (artist_ && d < kTitleMs + kArtistMs) return kArtist;
        return kNone;
    }
    // the line was taken (guidance) or the setting went off: what showed is over
    void stop() { since_ = -1; }
    // the line was taken while the track still wanted it: show the track again once the line is free
    void forget() { key_.clear(); since_ = -1; }
private:
    std::string key_;
    long long since_;
    bool artist_;
};

}  // namespace csong
