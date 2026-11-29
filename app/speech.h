// speech.h -- text to speech and sound files for trigger alerts.
//
// Two speech engines:
//   Piper     natural voice. One piper process stays running; text goes in
//             on its stdin and raw 16-bit audio comes back, ~65 ms later.
//   espeak-ng robotic but tiny; one process per line, WAV on stdout.
// Both feed one SDL audio stream, so urgent alerts can cut off the rest.
// Sound files are played by pw-play (PipeWire), which reads wav/ogg/mp3/flac.

#pragma once

#include <string>

enum tts_engine_t
{
	TTS_OFF,
	TTS_PIPER,
	TTS_ESPEAK,
	NUM_TTS
};

// starts audio and the chosen engine (from cfg); call again after settings change
void	Speech_Start ();
void	Speech_Stop ();

// says text; interrupt drops whatever is still being said first
void	Speech_Say (const std::string &text, bool interrupt);
void	Speech_PlaySound (const std::string &path);

// stops speech now (the panic button)
void	Speech_Silence ();

// "" when ready, else why speech won't work (missing piper, voice, espeak-ng)
std::string	Speech_Problem ();

// reaps finished sound players; call once a frame
void	Speech_Tick ();
