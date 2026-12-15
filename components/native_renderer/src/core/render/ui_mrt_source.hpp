#pragma once
#include <algorithm>
#include <cctype>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mcvr::ui {
// The main UI contract is one vec4 at location zero. A second pipeline variant
// forwards that value after the original entry point, including early returns;
// discard still terminates the whole invocation. Off-screen programs stay intact.
inline std::string mrtFragmentSource(std::string source) {
    std::string code = source;
    enum class Token { code, line, block, quoted } token = Token::code;
    for (size_t i = 0; i < code.size(); ++i) {
        const char c = source[i], next = i + 1 < source.size() ? source[i + 1] : 0;
        if (token == Token::code && c == '/' && next == '/') {
            token = Token::line;
            code[i] = ' ';
        } else if (token == Token::code && c == '/' && next == '*') {
            token = Token::block;
            code[i] = ' ';
        } else if (token == Token::code && c == '"') {
            token = Token::quoted;
            code[i] = ' ';
        } else if (token == Token::line) {
            if (c == '\n')
                token = Token::code;
            else
                code[i] = ' ';
        } else if (token == Token::block) {
            if (c == '*' && next == '/') {
                code[i] = code[i + 1] = ' ';
                ++i;
                token = Token::code;
            } else if (c != '\n')
                code[i] = ' ';
        } else if (token == Token::quoted) {
            if (c == '\\' && next) {
                code[i] = code[i + 1] = ' ';
                ++i;
            } else {
                if (c == '"') token = Token::code;
                if (c != '\n') code[i] = ' ';
            }
        }
    }
    static const std::regex output(
        R"(\blayout\s*\(([^)]*)\)\s*(?:(?:flat|smooth|noperspective|centroid|sample|invariant)\s+)*out\s+(\w+)\s+(\w+)\s*([^;]*);)");
    static const std::regex location(R"(\blocation\s*=\s*(\d+))");
    static const std::regex entry(R"(\bvoid\s+(main)\s*\(\s*(?:void\s*)?\)\s*\{)");
    static const std::regex mainMacro(R"((?:^|\n)\s*#\s*define\s+main\b)");
    if (std::regex_search(code, mainMacro)) throw std::invalid_argument("UI MRT entry point cannot be a macro");
    struct Edit {
        size_t at, count;
        std::string value;
    };
    std::vector<Edit> edits;
    std::string color;
    for (std::sregex_iterator it(code.begin(), code.end(), output), end; it != end; ++it) {
        std::smatch binding;
        const auto layout = (*it)[1].str();
        if (!std::regex_search(layout, binding, location)) continue;
        if (std::stoul(binding[1].str()) == 0) {
            if (!color.empty() || (*it)[2].str() != "vec4" ||
                !std::all_of((*it)[4].first, (*it)[4].second, [](unsigned char c) { return std::isspace(c); }))
                throw std::invalid_argument("UI MRT requires one vec4 color at location zero");
            color = (*it)[3].str();
        } else {
            // Secondary off-screen outputs are private in the main-target variant.
            // Their original declarations are retained by the off-screen pipeline.
            edits.push_back({size_t(it->position()), size_t(it->length()),
                             (*it)[2].str() + " " + (*it)[3].str() + (*it)[4].str() + ";"});
        }
    }
    if (color.empty()) throw std::invalid_argument("UI MRT has no primary color output");
    std::vector<std::smatch> mains;
    for (std::sregex_iterator it(code.begin(), code.end(), entry), end; it != end; ++it) mains.push_back(*it);
    if (mains.size() != 1) throw std::invalid_argument("UI MRT requires one main definition");
    const auto fresh = [&](std::string name) {
        while (code.find(name) != std::string::npos) name += '_';
        return name;
    };
    const auto original = fresh("radianceMrtMain"), secondary = fresh("radianceMrtColor");
    edits.push_back({size_t(mains[0].position(1)), size_t(mains[0].length(1)), original});
    std::sort(edits.begin(), edits.end(), [](const auto &a, const auto &b) { return a.at > b.at; });
    for (const auto &edit : edits) source.replace(edit.at, edit.count, edit.value);
    source += "\nlayout(location=1) out vec4 " + secondary + ";\nvoid main() { " + original + "(); " + secondary +
              " = " + color + "; }\n";
    return source;
}
} // namespace mcvr::ui
