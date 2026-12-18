// Host test of cluster_song.hpp: when the song line shows the title, the artist or nothing.
//   - a new track: title 5 s, then artist 5 s, then nothing; without an artist only the title;
//   - the same track again, a pause and a resume show nothing; nothing while the phone is not the main source;
//   - forget() after a guidance took the line shows the track again; stop() does not;
//   - the source files compare as the plugin's "Listen to" tick; the now-playing file's two lines.
//   g++ -std=gnu++0x -Wall -Wextra -I. test_cluster_song_host.cpp -o /tmp/tcs && /tmp/tcs
#include "cluster_song.hpp"
#include <stdio.h>

static int g_fail = 0, g_n = 0;
static void check(bool ok, const char* what) {
    ++g_n;
    if (!ok) { ++g_fail; printf("FAIL: %s\n", what); }
}

int main() {
    csong::Track a; a.title = "Song A"; a.artist = "Artist A";
    csong::Track b; b.title = "Song B";
    {
        csong::Line l;
        check(l.what(0) == csong::Line::kNone, "nothing before a track");
        check(l.update(a, true, 1000), "a new track starts");
        check(l.what(1000) == csong::Line::kTitle && l.what(5999) == csong::Line::kTitle, "title for 5 s");
        check(l.what(6000) == csong::Line::kArtist && l.what(10999) == csong::Line::kArtist, "then the artist for 5 s");
        check(l.what(11000) == csong::Line::kNone, "then nothing");
        check(!l.update(a, true, 12000) && l.what(12000) == csong::Line::kNone, "the same track again: nothing");
        check(!l.update(a, false, 13000), "paused: nothing");
        check(!l.update(a, true, 14000), "resumed, same track: nothing");
        check(l.update(b, true, 20000), "the next track");
        check(l.what(24999) == csong::Line::kTitle && l.what(25000) == csong::Line::kNone, "no artist: title only");
    }
    {
        csong::Line l;
        check(!l.update(a, false, 0) && l.what(0) == csong::Line::kNone, "not playing or not the source: nothing");
        csong::Track empty;
        check(!l.update(empty, true, 0), "no title: nothing");
        check(l.update(a, true, 0), "playing");
        l.stop();
        check(l.what(1) == csong::Line::kNone && !l.update(a, true, 2), "stop(): gone, not shown again");
        l.forget();
        check(l.update(a, true, 3) && l.what(3) == csong::Line::kTitle, "forget(): shown again");
    }
    check(csong::phoneIsSource("f3", "f3"), "source = aux");
    check(csong::phoneIsSource("00bb", ""), "no aux file: 00bb");
    check(csong::phoneIsSource("bb", ""), "hex compare, as the plugin");
    check(!csong::phoneIsSource("f3", "f6"), "another source");
    check(!csong::phoneIsSource("", "f3") && !csong::phoneIsSource("none", ""), "no source");
    {
        const csong::Track t = csong::parse("Title\r\nArtist\n-1 0\n");
        check(t.title == "Title" && t.artist == "Artist", "two lines, CR dropped");
        const csong::Track u = csong::parse("Only a title");
        check(u.title == "Only a title" && u.artist.empty(), "one line");
        check(csong::parse("").title.empty(), "empty file");
    }
    printf("%d of %d checks passed\n", g_n - g_fail, g_n);
    return g_fail ? 1 : 0;
}
