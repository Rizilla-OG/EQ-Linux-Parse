// piper_voice.h -- makes newer Piper voices work with the 2023 Piper program.
//
// Newer voices' .onnx.json files list phonemes made of several characters in
// phoneme_id_map; the 2023 Piper program stops with "Phonemes must be one
// codepoint". Dropping those keys fixes it (they're never asked for).

#pragma once

#include <string>

// rewrites the voice's .onnx.json without multi-character phonemes;
// *removed says how many went (0: nothing to fix, the file is left alone)
bool PiperVoice_Fix (const std::string &json_path, int *removed, std::string *error);
