// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Based on aa_media_out.cpp / aa_media_out.hpp of valinet's fork (https://github.com/valinet/nbt-android-auto at
// f656542), Copyright (c) 2026 Valentin Radu, there under the PolyForm Noncommercial License 1.0.0; see NOTICE.md.
// Changes for this project (2026-12-07): only the prompt output is kept.
//
// aa_prompt_out: Android Auto prompts into the car's prompt connection.
//
// This project's music goes through audio.fifo into its Bluetooth entry, and prompts over music are mixed into that
// (aa_video_capture.cpp). A prompt without music is not heard there (car 2026-12-01: the Assistant's answer was written
// and read by the car's player, yet silent; the phone's player was paused then). Such sound goes here instead, as in
// valinet's fork: into io-amp input input_stereo_3 over ConnectionMaster connection b8, which nbt_knob builds while
// /fs/ram3/nbt-aa-prompt exists and is fresh, and reports with /fs/ram3/nbt-aa-prompt-ready. b8 interrupts: the car
// mutes its main source, whatever it is, while it stands.
//
// The A2I client library is loaded with dlopen (/opt/sys/lib/liba2i_client.so). The input is open only while a prompt
// is requested; a thread fills its buffers as the input asks for them.
#ifndef AA_PROMPT_OUT_HPP
#define AA_PROMPT_OUT_HPP

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace promptout {

// Where the sound comes from. All three are called from the output's thread and must not block.
struct Source {
    bool (*pending)();                                      // sound for this output is waiting, or came a moment ago
    void (*fill)(int16_t* out, size_t frames, bool play);   // 48 kHz stereo; play = false: silence, the sound waits
    void (*failed)();                                       // b8 was not built: the caller plays it another way
};

// Loads the A2I library and starts the thread. False if the library is not there (then nothing else here does anything).
bool start(const char* endpoint, const Source& source);
// Ends the thread, takes the request back and closes the input. Safe when start() failed or was not called.
void stop();

} // namespace promptout
} // namespace nbt

#endif // AA_PROMPT_OUT_HPP
