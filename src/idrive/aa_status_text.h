// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Copyright (c) 2026 the NBT Android Auto contributors
//
// aa_status_text.h: which status line the page shows for native_service's state file (/fs/ram3/nbt-aa-state).
// The mapping is pure (text in, text id out) so that the plugin and the host test (test_aa_status_text.cpp) compile the
// same code. C++98 (gcc 4.4): no nullptr, no auto, no <string>.
//
// Two things are decided from the state file and they are kept apart:
//   *running  "a session may be brought to the front": true for every state=running, whatever the lines below say. It is what
//             the hold page, the show request, the call screen and the parking-return code ask for. It must never depend on
//             how far the session has come: the picture can only appear once the page is in front, so a page that waited for
//             the picture would wait for itself.
//   the text  the line on the page. Only here the session's progress is used (carplay= / carplay_age= / picture=, written by
//             native_service, see native_status.h): "connected" (kTxtRunning) is shown only for a picture the car took.
//
// Text ids: the ones the page has always had (2..9, 46) keep their numbers; kTxtConnecting and kTxtPicture are new
// (make_aa_entry_resources.py). The full-screen page has padded copies of the status lines (kHoldPadFirst..): the nine old
// ones in the order of kHoldPadOf, the two new ones at kHoldPadConnecting / kHoldPadPicture (79 is taken by a hint line).
#ifndef NBT_AA_STATUS_TEXT_H
#define NBT_AA_STATUS_TEXT_H

#include <string.h>
#include <stdlib.h>

enum { kTxtConnectUsb=2, kTxtNoPhone=3, kTxtStarting=4, kTxtRunning=5, kTxtReplug=6, kTxtUnsupported=7,
       kTxtServiceDown=8, kTxtSeveral=9, kTxtReboot=46,
       kTxtConnecting=47,   // the phone is there, the session is being built up (or ended and may come back)
       kTxtPicture=48 };    // the session streams, the picture is not on the car's screen yet
enum { kHoldPadConnecting=80, kHoldPadPicture=81 };
// after this many seconds without a new AirPlay session the page asks for a reconnect
const long kReplugAfterSeconds=10;

// the value of a "name=" line of the state file (name includes the '='), 0 if there is none; at the start of a line
// only, so "carplay=" is not found in "kind=carplay" and "carplay_age=" is a line of its own
inline bool aaStateValue(const char* buf,const char* name,char* out,unsigned size) {
    const size_t nl=strlen(name);
    for(const char* p=buf;p&&*p;) {
        if(!strncmp(p,name,nl)) {
            const char* v=p+nl;
            unsigned n=0;
            while(v[n]&&v[n]!='\n'&&n+1<size){out[n]=v[n];++n;}
            out[n]=0;
            return true;
        }
        p=strchr(p,'\n');
        if(p)++p;
    }
    return false;
}

inline bool aaStateIs(const char* buf,const char* name,const char* value) {
    char v[40];
    return aaStateValue(buf,name,v,sizeof(v))&&!strcmp(v,value);
}

// CarPlay while state=running: the text for the stage nbt_carplay is in (cp_stage.h names). Only a streaming session whose
// picture the car took is "connected"; every other stage, a stage this plugin does not know and a session that ended while
// nbt_carplay is still there are honest about it.
inline unsigned aaCarplayText(const char* buf,const char* stage) {
    if(!strcmp(stage,"streaming")||!strcmp(stage,"screen-connected"))
        return aaStateIs(buf,"picture=","presented")?kTxtRunning:kTxtPicture;
    if(!strcmp(stage,"closed")) {
        char age[24];
        const bool have=aaStateValue(buf,"carplay_age=",age,sizeof(age));
        return have&&atol(age)>=kReplugAfterSeconds?kTxtReplug:kTxtConnecting;
    }
    return kTxtConnecting;   // starting, attached, iap2-authenticated, ... setup-done, and anything unknown
}

// the status text for native_service's state file; *running = a session is there (state=running), see above
inline unsigned aaStatusText(const char* buf,bool* running) {
    const bool phone=strstr(buf,"phone=1")!=0;
    if(strstr(buf,"state=running")) {
        *running=true;
        if(strstr(buf,"kind=carplay")) {
            char stage[40];
            if(aaStateValue(buf,"carplay=",stage,sizeof(stage)))return aaCarplayText(buf,stage);
            return kTxtRunning;   // a service from before the stage lines: as it was
        }
        // Android Auto (or no kind): the picture line says whether the car took a picture; no line (the old modes, an older
        // service): as it was
        if(aaStateIs(buf,"picture=","waiting"))return kTxtPicture;
        return kTxtRunning;
    }
    if(strstr(buf,"state=connecting")||strstr(buf,"state=starting_decoder")||strstr(buf,"state=draining")) return kTxtStarting;
    if(strstr(buf,"state=replug_required")) return kTxtReplug;
    if(strstr(buf,"state=unsupported_device")) return kTxtUnsupported;
    if(strstr(buf,"state=several_devices")) return kTxtSeveral;
    if(strstr(buf,"state=waiting_for_hmi")) return phone?kTxtStarting:kTxtNoPhone;   // request just written
    if(strstr(buf,"state=waiting_for_phone")) return kTxtNoPhone;
    return kTxtConnectUsb;
}

#endif
