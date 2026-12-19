// What GitHub answers about a release. Nothing is asked over the network;
// "updates_tests live" asks the real site.
#include "updates.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

using State = xmb::UpdateStatus::State;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) ++failures;
  std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
}

std::string release(const std::string& tag, const std::string& name, const std::string& url) {
  return R"({"tag_name":")" + tag + R"(","body":"## Новое\r\n\r\n- **Фон** тем\r\n- `Музыка`\r\n","assets":[)" +
         R"({"name":"notes.txt","size":5,"browser_download_url":"https://github.com/a/b/releases/download/x/notes.txt"},)" +
         R"({"name":")" + name + R"(","size":39000000,"digest":"sha256:00ff","browser_download_url":")" + url + "\"}]}";
}
const std::string kGood = "https://github.com/a/b/releases/download/v1.12.0/SwitchXMB.nro";
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "live") == 0) {
    xmb::Updater updater;
    updater.check({});
    while (updater.status().state == State::asking) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const xmb::UpdateStatus now = updater.status();
    std::printf("state %d, version %s, %llu bytes, %s\n%s\n", static_cast<int>(now.state), now.version.c_str(),
                static_cast<unsigned long long>(now.size), now.digest.c_str(), now.notes.c_str());
    if (argc < 3 || now.state != State::found) return 0;
    updater.fetch(argv[2], {});
    while (updater.status().state == State::loading) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::printf("state %d\n", static_cast<int>(updater.status().state));
    return 0;
  }
  const xmb::UpdateStatus found = xmb::read_release(release("v1.12.0", "SwitchXMB.nro", kGood), "a/b", "1.11.0");
  check(found.state == State::found && found.version == "1.12.0" && found.url == kGood && found.size == 39000000 &&
            found.digest == "sha256:00ff", "a newer release is found");
  check(found.notes == "Новое\nФон тем\nМузыка", "its notes lose the Markdown");
  std::string many = release("v1.12.0", "SwitchXMB.nro", kGood);
  std::string lines;
  for (int i = 0; i < 40; ++i) lines += "- строка\\n";
  many.replace(many.find("## "), 3, lines);
  const std::string cut = xmb::read_release(many, "a/b", "1.11.0").notes;
  check(std::count(cut.begin(), cut.end(), '\n') == 7 && cut.ends_with("строка…"), "long notes are cut at a line");
  check(xmb::read_release(release("1.11.0", "SwitchXMB.nro", kGood), "a/b", "1.11.0").state == State::newest, "the same version is not offered");
  check(xmb::read_release(release("v1.9", "SwitchXMB.nro", kGood), "a/b", "1.11.0").state == State::newest, "an older one is not offered");
  check(xmb::read_release(release("v2.0", "SwitchXMB.zip", kGood), "a/b", "1.11.0").state == State::newest, "a release without the program is not offered");
  check(xmb::read_release(release("v2.0", "SwitchXMB.nro", "https://example.com/SwitchXMB.nro"), "a/b", "1.11.0").state == State::newest,
        "a file from another place is not taken");
  check(xmb::read_release(release("../../x", "SwitchXMB.nro", kGood), "a/b", "1.11.0").state == State::failed, "a strange version is refused");
  check(xmb::read_release("<html>", "a/b", "1.11.0").state == State::failed, "an answer that is not JSON is a failure");
  std::printf("RESULT  %d failed\n", failures);
  return failures == 0 ? 0 : 1;
}
