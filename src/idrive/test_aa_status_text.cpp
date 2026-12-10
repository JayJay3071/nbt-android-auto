// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Copyright (c) 2026 the NBT Android Auto contributors
//
// Host test for the status line of the HMI page: aa_status_text.h (the mapping from native_service's state file to a text id)
// and the plugin's own holdText() and readStatus() (taken from aa_entry_plugin.cpp as text, not copied, so the test runs
// against the plugin as it is). What is not tested: the HMI itself (no HMI framework here), how the texts look on the car's
// screen, whether iDrive shows the padded copies as intended.
//
// Build and run (repository root; the awk lines cut holdText and readStatus out of the plugin):
//   awk '/^const unsigned kHoldPadOf\[\]/{on=1} on{print} on&&/^}/{exit}' src/idrive/aa_entry_plugin.cpp > <tmp>/hold.inc
//   awk '/^int g_phoneKind=0;/{on=1} on{print} /^unsigned readStatus\(/{p=1} p&&/^}/{exit}' src/idrive/aa_entry_plugin.cpp > <tmp>/read.inc
//   g++ -std=gnu++98 -Wall -Wextra -I src/idrive -DHOLD_FILE='"<tmp>/hold.inc"' -DREAD_FILE='"<tmp>/read.inc"'
//       src/idrive/test_aa_status_text.cpp -o <tmp>/t && <tmp>/t
// Against an older plugin (git show <rev>:src/idrive/aa_entry_plugin.cpp): cut holdText, readStatus and statusText out of that
// file the same way (awk '/^static unsigned statusText\(/{on=1} on{print} on&&/^}/{exit}' for the last) and build with
// -DOLD_PLUGIN -DSTATUS_FILE='"<tmp>/status.inc"': aaStatusText is then the old function; the tests of the new behaviour fail.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "aa_status_text.h"
#ifdef OLD_PLUGIN
#include STATUS_FILE   // the old plugin's statusText(), cut out of that file; from here on the tests call it
#define aaStatusText statusText
#endif

static char g_state_path[300];
static const char* kState=g_state_path;
const unsigned kHoldPadFirst=70;
#include HOLD_FILE
#include READ_FILE

static int g_checks=0,g_failed=0;
#define CHECK(c) do{++g_checks;if(!(c)){++g_failed;printf("  FAILED: %s (line %d)\n",#c,__LINE__);}}while(0)

static void put(const char* text) {
    FILE* f=fopen(g_state_path,"w");
    if(f){fputs(text,f);fclose(f);}
}

// the state file as native_service writes it: state, phone, session, reboot, kind, then the lines of native_status.h
static unsigned textOf(const char* state,const char* kind,const char* extra,bool* running,int reboot=0) {
    char buf[400];
    snprintf(buf,sizeof(buf),"state=%s\nphone=1\nsession=3\nreboot=%d\nkind=%s\n%s",state,reboot,kind,extra);
    *running=false;
    return aaStatusText(buf,running);
}

static unsigned cp(const char* stage,const char* picture,bool* running,const char* age=0) {
    char extra[120];
    snprintf(extra,sizeof(extra),"carplay=%s\n%s%s%s%s",stage,age?"carplay_age=":"",age?age:"",age?"\n":"",picture);
    return textOf("running","carplay",extra,running);
}

static void testLegacyFiles() {
    printf("a state file without the new lines is shown as before\n");
    bool r;
    CHECK(textOf("running","carplay","",&r)==kTxtRunning&&r);
    CHECK(textOf("running","android","",&r)==kTxtRunning&&r);
    CHECK(textOf("running","none","",&r)==kTxtRunning&&r);
}

static void testCarplayStages() {
    printf("CarPlay: only a streaming session whose picture the car took is connected\n");
    bool r;
    const char* const early[]={"starting","attached","iap2-authenticated","session-requested","airplay-connected",
                               "pair-verify-done","setup-done"};
    for(unsigned i=0;i<sizeof(early)/sizeof(early[0]);++i) {
        CHECK(cp(early[i],"picture=waiting\n",&r)==kTxtConnecting&&r);
        CHECK(cp(early[i],"picture=presented\n",&r)==kTxtConnecting&&r);   // a picture of an earlier stage is not this session
    }
    CHECK(cp("screen-connected","picture=waiting\n",&r)==kTxtPicture&&r);
    CHECK(cp("streaming","picture=waiting\n",&r)==kTxtPicture&&r);
    CHECK(cp("streaming","",&r)==kTxtPicture&&r);   // no picture line: not shown
    CHECK(cp("streaming","picture=presented\n",&r)==kTxtRunning&&r);
    CHECK(cp("screen-connected","picture=presented\n",&r)==kTxtRunning&&r);
    CHECK(cp("no-such-stage","picture=presented\n",&r)==kTxtConnecting&&r);
}

static void testSessionEndedWhileTheProcessLives() {
    printf("CarPlay: the AirPlay session ended while nbt_carplay lives (state=running still)\n");
    bool r;
    CHECK(cp("closed","picture=presented\n",&r,"0")==kTxtConnecting&&r);
    CHECK(cp("closed","picture=presented\n",&r,"9")==kTxtConnecting&&r);
    CHECK(cp("closed","picture=presented\n",&r,"10")==kTxtReplug&&r);
    CHECK(cp("closed","picture=presented\n",&r,"64")==kTxtReplug&&r);   // the car log: a minute without AirPlay
    CHECK(cp("closed","picture=waiting\n",&r)==kTxtConnecting&&r);       // no age line: not yet old
    CHECK(cp("closed","picture=presented\n",&r,"x")==kTxtConnecting&&r);
    CHECK(cp("closed","picture=presented\n",&r,"64")!=kTxtRunning);
}

static void testAndroidAuto() {
    printf("Android Auto: the picture line decides, no line is as before\n");
    bool r;
    CHECK(textOf("running","android","picture=waiting\n",&r)==kTxtPicture&&r);
    CHECK(textOf("running","android","picture=presented\n",&r)==kTxtRunning&&r);
    CHECK(textOf("running","android","",&r)==kTxtRunning&&r);
    CHECK(textOf("running","android","carplay=closed\ncarplay_age=99\n",&r)==kTxtRunning&&r);   // CarPlay lines mean nothing here
}

static void testLineMatching() {
    printf("lines are matched whole: kind=carplay is not carplay=, carplay_age= is its own line\n");
    bool r;
    char out[40];
    CHECK(!aaStateValue("kind=carplay\n","carplay=",out,sizeof(out)));
    CHECK(!aaStateValue("carplay_age=5\n","carplay=",out,sizeof(out)));
    CHECK(aaStateValue("kind=carplay\ncarplay=streaming\n","carplay=",out,sizeof(out))&&!strcmp(out,"streaming"));
    CHECK(aaStateValue("carplay=closed","carplay=",out,sizeof(out))&&!strcmp(out,"closed"));   // last line without a newline
    // an older plugin buffer cut inside a line: a half stage name is not a stage
    CHECK(cp("strea","picture=presented\n",&r)==kTxtConnecting&&r);
}

// The text does not decide "a session is there": *running is true for state=running whatever the lines say, false otherwise.
// This is what keeps the hold page, the show request and the parking-return code from waiting for the picture (which only
// comes once the page is in front).
static void testRunningNeverWaitsForThePicture() {
    printf("*running depends on state=running only, never on the stage or the picture\n");
    const char* const stages[]={"starting","attached","iap2-authenticated","session-requested","airplay-connected",
                                "pair-verify-done","setup-done","screen-connected","streaming","closed","unknown-stage"};
    const char* const pictures[]={"","picture=waiting\n","picture=presented\n"};
    const char* const ages[]={0,"0","99"};
    bool r;
    for(unsigned i=0;i<sizeof(stages)/sizeof(stages[0]);++i)
        for(unsigned j=0;j<3;++j)
            for(unsigned k=0;k<3;++k) {
                cp(stages[i],pictures[j],&r,ages[k]);
                CHECK(r);
            }
    for(unsigned j=0;j<3;++j) {   // Android Auto
        textOf("running","android",pictures[j],&r);
        CHECK(r);
    }
    // and the other way round: a picture or a stage without state=running is no session
    const char* const others[]={"waiting_for_phone","several_devices","waiting_for_hmi","connecting","unsupported_device",
                                "replug_required","starting_decoder","draining","stopped","garbage"};
    for(unsigned i=0;i<sizeof(others)/sizeof(others[0]);++i) {
        textOf(others[i],"carplay","carplay=streaming\npicture=presented\n",&r);
        CHECK(!r);
    }
}

static void testOtherStatesUnchanged() {
    printf("the other states keep their texts (and their ids)\n");
    bool r;
    CHECK(textOf("waiting_for_phone","none","",&r)==kTxtNoPhone&&!r);
    CHECK(textOf("waiting_for_hmi","none","",&r)==kTxtStarting&&!r);   // phone=1 in the helper
    CHECK(textOf("connecting","android","",&r)==kTxtStarting);
    CHECK(textOf("starting_decoder","carplay","",&r)==kTxtStarting);
    CHECK(textOf("draining","carplay","carplay=streaming\npicture=presented\n",&r)==kTxtStarting);
    CHECK(textOf("replug_required","android","",&r)==kTxtReplug);
    CHECK(textOf("unsupported_device","none","",&r)==kTxtUnsupported);
    CHECK(textOf("several_devices","none","",&r)==kTxtSeveral);
    CHECK(textOf("stopped","none","",&r)==kTxtConnectUsb);
    CHECK(kTxtConnectUsb==2&&kTxtNoPhone==3&&kTxtStarting==4&&kTxtRunning==5&&kTxtReplug==6&&kTxtUnsupported==7&&
          kTxtServiceDown==8&&kTxtSeveral==9&&kTxtReboot==46);
}

static void testReadStatus() {
    printf("readStatus: the file, the age limit and the reboot override\n");
    bool r;
    unlink(g_state_path);
    CHECK(readStatus(&r)==kTxtServiceDown&&!r);
    put("state=running\nphone=1\nsession=3\nreboot=0\nkind=carplay\ncarplay=streaming\npicture=waiting\n");
    CHECK(readStatus(&r)==kTxtPicture&&r&&g_phoneKind==2);
    put("state=running\nphone=1\nsession=3\nreboot=0\nkind=carplay\ncarplay=streaming\npicture=presented\n");
    CHECK(readStatus(&r)==kTxtRunning&&r);
    put("state=running\nphone=1\nsession=3\nreboot=1\nkind=carplay\ncarplay=streaming\npicture=presented\n");
    CHECK(readStatus(&r)==kTxtReboot&&r);   // reboot=1 wins over any text, and *running stays what the state says
    put("state=running\nphone=1\nsession=3\nreboot=1\nkind=carplay\ncarplay=closed\ncarplay_age=40\n");
    CHECK(readStatus(&r)==kTxtReboot&&r);
    put("state=running\nphone=1\nsession=4\nreboot=0\nkind=android\npicture=waiting\n");
    CHECK(readStatus(&r)==kTxtPicture&&r&&g_phoneKind==1);
    // a state file that is a little old is still read, a stale one is "service not running"
    struct timespec ts[2];
    struct stat st;
    stat(g_state_path,&st);
    ts[0].tv_sec=ts[1].tv_sec=time(0)-20;ts[0].tv_nsec=ts[1].tv_nsec=0;
    CHECK(utimensat(AT_FDCWD,g_state_path,ts,0)==0);
    CHECK(readStatus(&r)==kTxtServiceDown&&!r);
    // the longest state file the service writes (every line at its longest) fits the 256-byte buffer
    put("state=starting_decoder\nphone=1\nsession=4294967295\nreboot=1\nkind=carplay\ncarplay=iap2-authenticated\ncarplay_age=999999\npicture=presented\n");
    CHECK(readStatus(&r)==kTxtReboot);
    unlink(g_state_path);
}

static void testHoldText() {
    printf("the full-screen page: padded copies, old ids unchanged, the new ones at 80 / 81\n");
    const unsigned old[]={2,3,4,5,6,7,8,9,46};
    for(unsigned i=0;i<9;++i)CHECK(holdText(old[i])==70+i);
    CHECK(holdText(kTxtConnecting)==80&&kHoldPadConnecting==80);
    CHECK(holdText(kTxtPicture)==81&&kHoldPadPicture==81);
    CHECK(holdText(1)==1&&holdText(50)==50);
}

int main() {
    char dir[]="/tmp/aa-status-XXXXXX";
    if(!mkdtemp(dir)){perror("mkdtemp");return 2;}
    snprintf(g_state_path,sizeof(g_state_path),"%s/state",dir);
    testLegacyFiles();
    testCarplayStages();
    testSessionEndedWhileTheProcessLives();
    testAndroidAuto();
    testLineMatching();
    testRunningNeverWaitsForThePicture();
    testOtherStatesUnchanged();
    testReadStatus();
    testHoldText();
    unlink(g_state_path);
    rmdir(dir);
    printf("%d checks, %d failed\n",g_checks,g_failed);
    return g_failed?1:0;
}
