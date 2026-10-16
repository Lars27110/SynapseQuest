#pragma once
#include <string>

namespace syn::profanity {
// Port of the Profanity Detector used by the original mod (MIT licence, Copyright (c) 2019).
// Censors profanities in `sentence` with `censor` characters (ASCII case-insensitive).
std::string Censor(const std::string& sentence, char censor = '*');
}
