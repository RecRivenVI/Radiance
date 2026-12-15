#include "core/render/ui_mrt_source.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
int main(int argc, char **argv) {
    using mcvr::ui::mrtFragmentSource;
    const auto source = std::string(
        "#version 460\n// layout(location=0) out int fake;\nlayout(location=0) out vec4 color;\nvoid main(){ if(gl_FragCoord.x<1) discard; if(gl_FragCoord.x<2){color=vec4(0);return;} color=vec4(1); }\n");
    const auto converted = mrtFragmentSource(source);
    assert(converted.find("void radianceMrtMain()") != std::string::npos);
    assert(converted.find("radianceMrtMain(); radianceMrtColor = color;") != std::string::npos);
    assert(converted.find("discard;") != std::string::npos && converted.find("return;") != std::string::npos);
    const auto multi = mrtFragmentSource(
        "layout(location=0) out vec4 c; layout(location=1) flat out uvec4 data; void main(){c=vec4(1);data=uvec4(1);}");
    assert(multi.find("uvec4 data;") != std::string::npos && multi.find("flat out uvec4") == std::string::npos);
    for (const auto *invalid :
         {"void main(){}", "layout(location=0)out ivec4 c;void main(){}",
          "layout(location=0)out vec4 c[2];void main(){}", "layout(location=0)out vec4 c;void main();",
          "#define main f\nlayout(location=0)out vec4 c;void main(){}"}) {
        bool rejected = false;
        try {
            (void)mrtFragmentSource(invalid);
        } catch (const std::invalid_argument &) { rejected = true; }
        assert(rejected);
    }
    size_t corpus = 0;
    if (argc == 2)
        for (const auto &file : std::filesystem::directory_iterator(argv[1]))
            if (file.path().extension() == ".frag") {
                std::ifstream input(file.path());
                const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
                try {
                    (void)mrtFragmentSource(text);
                    ++corpus;
                } catch (const std::exception &error) {
                    std::cerr << file.path() << ": " << error.what() << '\n';
                    return 1;
                }
            }
    std::cout << "UI MRT source: original returns/discard, output isolation, invalid contracts and " << corpus
              << " captured production programs passed\n";
}
