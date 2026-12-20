#include "nxrpg/glyph_support.hpp"
#include "nxrpg/glyph_ttf.hpp"
#include "test_common.hpp"
#include <array>
#include <iterator>

struct Glyph { uint16_t cp; bool full; std::array<uint16_t, 12> rows; };
constexpr Glyph glyphs[] = {
#include "nxrpg/glyph_rows.hpp"
};

int main() {
  using nxglyph::MissLog;
  NXRPG_CHECK(nxglyph::cjk(U'中') && nxglyph::cjk(U'文'));
  NXRPG_CHECK(!nxglyph::cjk(U'A') && !nxglyph::cjk(U'✔'));
  NXRPG_CHECK(sizeof(nxglyph::ttf) > 1000 && nxglyph::ttf[1] == 1);
  for (auto &glyph : glyphs) {
    NXRPG_CHECK(glyph.full && std::any_of(glyph.rows.begin(), glyph.rows.end(), [](auto row){return row != 0;}));
    for (auto row : glyph.rows) NXRPG_CHECK(row < 4096);
  }
  for (auto cp : std::u32string_view(U"✔✓☑☐✘←↑→↓★☆♥♡♪♫±×÷∞")) {
    NXRPG_CHECK(std::count_if(std::begin(glyphs), std::end(glyphs), [cp](const Glyph &g){return g.cp == cp;}) == 1);
  }
  nxrpg::test::TempDir root("glyphs");
  for (auto engine : {"rm2k", "rm2k3", "rmxp", "rmvx", "rmvxa", "rmmv", "rmmz"}) {
    MissLog log;
    auto file = (root.path() / engine).string();
    for (int i = 0; i < 500; ++i) {
      if (log.first(0x10fffd)) MissLog::write(0x10fffd, engine, "test face,Symbols", file.c_str());
    }
    std::ifstream input(file);
    std::string line;
    std::getline(input, line);
    NXRPG_CHECK(line.find(std::string("engine=") + engine + " char=\xf4\x8f\xbf\xbd U+10FFFD tried=test face,Symbols") != std::string::npos);
    NXRPG_CHECK(!std::getline(input, line));
    NXRPG_CHECK(!log.first(0xd800) && !log.first(10));
    for (unsigned i=0; i<200; ++i) log.first(0xe000+i);
    NXRPG_CHECK(log.count == 64);
  }
  return nxrpg::test::finish();
}
