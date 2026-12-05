// Ported from Mozc's unix/emacs/mozc_emacs_helper_lib.cc.
//
// Copyright 2010-2021, Google Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are
// met:
//
//     * Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//     * Redistributions in binary form must reproduce the above
// copyright notice, this list of conditions and the following disclaimer
// in the documentation and/or other materials provided with the
// distribution.
//     * Neither the name of Google Inc. nor the names of its
// contributors may be used to endorse or promote products derived from
// this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

#include "sexp.h"

#include <cstdio>
#include <cstdlib>

namespace shunti_emacs {
namespace {

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }
// absl::ascii_isgraph: '!'..'~'.  Bytes of UTF-8 (0x80 and above) are not graphic, as in Mozc.
bool IsGraph(char c) { return c > ' ' && c < 0x7f; }

}  // namespace

bool TokenizeSExpr(std::string_view input, std::vector<std::string>* output) {
    std::vector<std::string> results;
    for (auto it = input.begin(); it != input.end(); ++it) {
        if (IsSpace(*it)) continue;
        if (!IsGraph(*it)) return false;  // unrecognized control character (or a byte outside a string)
        switch (*it) {
            case ';':  // comment
                while (it != input.end() && *it != '\n') ++it;
                if (it == input.end()) --it;
                break;
            case '(':
            case ')':
            case '[':
            case ']':
            case '\'':
            case '`':
                results.emplace_back(1, *it);
                break;
            case '\"': {  // string
                const auto start = it++;
                for (bool escape = false;; ++it) {
                    if (it == input.end()) return false;  // unexpected end of string
                    if (escape) escape = false;
                    else if (*it == '\\') escape = true;
                    else if (*it == '\"') break;
                }
                results.emplace_back(start, it + 1);
                break;
            }
            default: {  // atom
                const auto start = it++;
                for (;; ++it) {
                    if (it == input.end() || !IsGraph(*it)) break;
                    const char c = *it;
                    if (c == ';' || c == '(' || c == ')' || c == '[' || c == ']' || c == '\'' || c == '`' || c == '\"') break;
                }
                results.emplace_back(start, it);
                --it;  // put the last char back
                break;
            }
        }
    }
    *output = std::move(results);
    return true;
}

std::string QuoteString(std::string_view str) {
    std::string out;
    out.reserve(str.size() + 2);
    out.push_back('\"');
    for (char c : str) {
        if (c == '\\' || c == '\"') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('\"');
    return out;
}

bool UnquoteString(std::string_view input, std::string* output) {
    output->clear();
    if (input.size() < 2 || input.front() != '\"' || input.back() != '\"') return false;
    std::string result;
    result.reserve(input.size());
    bool escape = false;
    for (char c : input.substr(1, input.size() - 2)) {
        if (escape) {
            switch (c) {
                case 'a': c = '\x07'; break;
                case 'b': c = '\x08'; break;
                case 't': c = '\x09'; break;
                case 'n': c = '\x0a'; break;
                case 'v': c = '\x0b'; break;
                case 'f': c = '\x0c'; break;
                case 'r': c = '\x0d'; break;
                case 'e': c = '\x1b'; break;
                case 's': c = '\x20'; break;
                case 'd': c = '\x7f'; break;
            }
            result.push_back(c);
            escape = false;
        } else if (c == '\\') {
            escape = true;
        } else if (c == '\"') {
            return false;
        } else {
            result.push_back(c);
        }
    }
    if (escape) return false;
    *output = std::move(result);
    return true;
}

void ErrorExit(std::string_view error, std::string_view message) {
    const std::string line = "((error . " + std::string(error) + ")(message . " + QuoteString(message) + "))\n";
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fflush(stdout);
    std::exit(1);
}

}  // namespace shunti_emacs
