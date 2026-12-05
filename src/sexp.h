// S-expression helpers, the same subset as Mozc's unix/emacs/mozc_emacs_helper_lib.cc (BSD-3-Clause,
// Google): the tokenizer, the string quoting and unquoting rules and the error line.  Kept byte for byte
// compatible so that mozc.el and elecxzy read this helper as they read Mozc's.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace shunti_emacs {

inline constexpr const char kErrScanError[] = "scan-error";
inline constexpr const char kErrWrongTypeArgument[] = "wrong-type-argument";
inline constexpr const char kErrWrongNumberOfArguments[] = "wrong-number-of-arguments";
inline constexpr const char kErrVoidFunction[] = "void-function";
inline constexpr const char kErrSessionError[] = "session-error";
inline constexpr const char kErrFileError[] = "file-error";

// Tokenizes one line.  Returns false for a control character or an unterminated string.
bool TokenizeSExpr(std::string_view input, std::vector<std::string>* output);
// "..." with \ and " escaped.  Other characters, newlines included, stay as they are.
std::string QuoteString(std::string_view str);
// The inverse of QuoteString, plus Emacs' \a \b \t \n \v \f \r \e \s \d escapes.
bool UnquoteString(std::string_view input, std::string* output);
// Prints ((error . ERROR)(message . "MESSAGE")) and exits with 1, as Mozc's helper does.
[[noreturn]] void ErrorExit(std::string_view error, std::string_view message);

}  // namespace shunti_emacs
