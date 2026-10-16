/*
 * Port of "Profanity Detector" (MIT License, Copyright (c) 2019) as bundled in the original Synapse mod.
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
 * associated documentation files, to deal in the Software without restriction... The above copyright
 * notice and this permission notice shall be included in all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
 */
#include "profanity.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

namespace syn::profanity {
namespace {
const char* const kWords[] = {
#include "profanity_words.inc"
};

std::string Lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }

// .NET char.IsPunctuation for the ASCII range (symbols such as $ + < = > ^ ` | ~ are NOT punctuation).
bool IsPunct(char c) { return c && std::strchr("!\"#%&'()*,-./:;?@[\\]_{}", c); }

bool GetCompleteWord(const std::string& toCheck, const std::string& prof, size_t& start, size_t& end, std::string& word) {
    if (toCheck.empty()) return false;
    std::string lc = Lower(toCheck), pl = Lower(prof);
    size_t at = lc.find(pl);
    if (at == std::string::npos) return false;
    start = at; end = at;
    while (start > 0) { char c = toCheck[start - 1]; if (c == ' ' || IsPunct(c)) break; start--; }
    while (end < toCheck.size()) { char c = toCheck[end]; if (c == ' ' || IsPunct(c)) break; end++; }
    word = lc.substr(start, end - start);
    return true;
}

std::string ReplaceAll(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t i = 0;
    while ((i = s.find(from, i)) != std::string::npos) { s.replace(i, from.size(), to); i += to.size(); }
    return s;
}
}  // namespace

std::string Censor(const std::string& sentence, char censor) {
    if (sentence.empty()) return {};
    // trim + lower + strip everything that is not a word char / whitespace
    size_t a = sentence.find_first_not_of(" \t\r\n"), b = sentence.find_last_not_of(" \t\r\n");
    std::string trimmed = a == std::string::npos ? "" : sentence.substr(a, b - a + 1);
    std::string clean;
    for (unsigned char c : Lower(trimmed))
        if (c >= 0x80 || std::isalnum(c) || c == '_' || c == ' ' || c == '\t' || c == '\r' || c == '\n') clean += (char)c;
    std::string joined; size_t i = 0;
    while (i <= clean.size()) {
        size_t j = clean.find(' ', i); if (j == std::string::npos) j = clean.size();
        if (j > i) joined += clean.substr(i, j - i) + " ";
        i = j + 1;
    }
    std::string joinedLower = Lower(joined);
    std::vector<std::string> swears;
    for (const char* w : kWords) if (*w && joinedLower.find(w) != std::string::npos) swears.push_back(w);
    std::stable_sort(swears.begin(), swears.end(), [](const std::string& x, const std::string& y) { return x.size() > y.size(); });

    std::string censored = sentence, tracker = sentence;
    for (const auto& word : swears) {
        if (word.find(' ') == std::string::npos) {
            size_t s, e; std::string found;
            while (GetCompleteWord(tracker, word, s, e, found)) {
                for (size_t k = s; k < e; k++) { if (found == word) censored[k] = censor; tracker[k] = censor; }
                if (s == e) break;  // safety: zero-length match cannot progress
            }
        } else {
            std::string stars = word; for (auto& c : stars) if (c != ' ') c = censor;
            censored = ReplaceAll(censored, word, stars);
        }
    }
    return censored;
}
}  // namespace syn::profanity
