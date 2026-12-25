#include "test_common.hpp"
#include "launcher/services/rgss_dependencies.hpp"
#include <zlib.h>
using namespace nxrpg;
using namespace nxrpg::launcher;

#include "rgss_fixture.hpp"

int main() {
  test::TempDir temp("rgss_deps");
  auto root = temp.path();
  auto data = pack(R"rb(
    # Win32API.new('comment','Ignore')
    x = "Win32API.new('quote','Ignore')"
    @read = Win32API.new(
       'AudioExt.DLL', 'Read', 'p', 'i')
    Win32API.new('audioext','Read')
    Win32API.new('user32','FindWindow')
    Win32API.new('kernel32','Optional')
    Win32API.new('absent', 'Query')
  )rb");
  test::write_bytes(root / "AUDIOEXT.dll", "fixture, never executed");
  unsigned version = 0;
  for (auto ext : {"rxdata", "rvdata", "rvdata2"}) {
    auto file = root / "Data" / (std::string("Scripts.") + ext);
    test::write_bytes(file, data);
    auto r = inspect_rgss(root, "Game", ++version, true);
    NXRPG_CHECK(r.complete && r.scripts == 1 && r.calls.size() == 4);
    if (r.calls.size() == 4) {
      NXRPG_CHECK(r.calls[0].library == "audioext" && r.calls[0].status == DllStatus::Unsupported);
      NXRPG_CHECK(r.calls[1].library == "absent" && r.calls[1].status == DllStatus::Missing);
      NXRPG_CHECK(r.calls[2].status == DllStatus::Partial && r.calls[3].status == DllStatus::Wrapped);
    }
    for (auto& call : inspect_rgss(root, "Game", version, false).calls) NXRPG_CHECK(call.status == DllStatus::Disabled);
    test::write_bytes(file, data.substr(0, data.size()-1));
    NXRPG_CHECK(!inspect_rgss(root, "Game", version, true).complete);
  }
  test::write_bytes(root / "Project.ini", "[Game]\nScripts=Data\\Custom.rvdata2\n");
  test::write_bytes(root / ".nxrpg-paths.json", R"({"schemaVersion":1,"entries":[["Data/Custom.rvdata2","f0.rvdata2"],["absent.dll","f1.dll"]]})");
  test::write_bytes(root / ".nxrpg-data/f0.rvdata2", pack("Win32API.new('absent','Call')"));
  test::write_bytes(root / ".nxrpg-data/f1.dll", "fixture");
  auto r = inspect_rgss(root, "Project", 3, true);
  NXRPG_CHECK(r.complete && r.calls.size() == 1 && r.calls[0].status == DllStatus::Unsupported);
  test::write_bytes(root / ".nxrpg-data/f0.rvdata2", pack("Win32API.new(dynamic, 'Call')"));
  NXRPG_CHECK(!inspect_rgss(root, "Project", 3, true).complete);
  test::write_bytes(root / ".nxrpg-data/f0.rvdata2", pack(std::string(2100000, 'x')));
  NXRPG_CHECK(!inspect_rgss(root, "Project", 3, true).complete);
  test::write_bytes(root / "Project.ini", "[Game]\nScripts=../outside\n");
  NXRPG_CHECK(!inspect_rgss(root, "Project", 3, true).complete);
  return test::finish();
}
