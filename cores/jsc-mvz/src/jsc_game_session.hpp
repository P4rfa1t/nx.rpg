#pragma once
#include "mv_save_codec.hpp"
#include "jsc_mvz/audio_stream.hpp"
#include "jsc_mvz/v8_runtime.hpp"
#include "jsc_values.hpp"
#include "nxrpg/launch_manifest.hpp"
#include "nxrpg/paths.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <strings.h>
namespace nxrpg::jsc_mvz::game {
namespace fs = std::filesystem;
using namespace jsc;
inline std::string readFile(const fs::path &path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in)
    return {};
  auto n = in.tellg();
  if (n < 0 || n > 268435456)
    throw Error("Invalid file size");
  std::string result(size_t(n), '\0');
  in.seekg(0);
  if (!in.read(result.data(), n))
    throw Error("File read failed");
  return result;
}
inline Object buffer(Context c, const std::string &s) {
  auto p = std::make_unique<uint8_t[]>(s.size() + 1);
  memcpy(p.get(), s.data(), s.size());
  Value ex = nullptr;
  auto b = JSObjectMakeArrayBufferWithBytesNoCopy(
      c, p.release(), s.size(),
      [](void *p, void *) { delete[] static_cast<uint8_t *>(p); }, nullptr,
      &ex);
  if (!b || ex)
    throw Error("Cannot allocate JS buffer");
  return b;
}
using EncodedAudio = std::shared_ptr<const std::vector<uint8_t>>;
// This JS token owns only immutable encoded bytes. Active voices retain their
// own reference, and finalization never touches the mixer or joins a worker.
inline JSClassRef streamClass() {
  static JSClassRef type = [] {
    JSClassDefinition def = kJSClassDefinitionEmpty;
    def.className = "StreamClip";
    def.finalize = [](JSObjectRef token) {
      delete static_cast<EncodedAudio *>(JSObjectGetPrivate(token));
    };
    return JSClassCreate(&def);
  }();
  return type;
}
struct AudioClip {
  EncodedAudio stream;
  uint64_t frames = 0;
  std::vector<int16_t> samples;
  uint32_t rate = 0;
};
struct Session {
  fs::path root;
  std::string engine;
  FontRegistry &fonts;
  IAudioEngine &audio;
  IWindowInput &input;
  bool done = false;
  bool failed = false;
  unsigned decoded = 0;
  std::function<void(const std::string &)> logger{};
  const LaunchManifest *manifest = nullptr;
  RecoverableSaveStore *saves = nullptr;
  WorkerPool *workers = nullptr;
  bool closing = false;
  unsigned pending = 0;
  void log(const std::string &s) {
    if (logger)
      logger(s);
    else
      fprintf(stderr, "%s\n", s.c_str());
  }
  static fs::path checkedPath(fs::path base, const std::string &rel) {
    if (rel.find_first_of(":\\") != rel.npos || rel.find('\0') != rel.npos ||
        rel.starts_with('/'))
      throw Error("Invalid path");
    for (const auto &part : paths::from_utf8(rel)) {
      if (part == "." || part == ".." ||
          !strcasecmp(part.c_str(), ".nxrpg-save-txn"))
        throw Error("Invalid path component");
      base /= part;
#ifndef __SWITCH__
      if (fs::is_symlink(base))
        throw Error("Symbolic link not supported");
#endif
    }
    return base;
  }
  // Protect only callbacks; worker threads never touch JSC or guest memory.
  Value async(Context c, std::function<void()> work,
              std::function<Value()> result) {
    if (pending >= 128)
      throw Error("Too many pending game requests");
    auto error = std::make_shared<std::string>();
    Object resolve = nullptr, reject = nullptr;
    Value ex = nullptr;
    auto promise = JSObjectMakeDeferredPromise(c, &resolve, &reject, &ex);
    if (!promise || ex)
      throw Error("Cannot create game promise");
    JSValueProtect(c, resolve);
    JSValueProtect(c, reject);
    bool queued = false;
    try {
      queued = workers->submit(
          [work = std::move(work), error] {
            try {
              work();
            } catch (const std::exception &e) {
              *error = e.what();
            } catch (...) {
              *error = "Background task failed";
            }
          },
          [this, c, resolve, reject, result = std::move(result), error] {
            --pending;
            if (!closing) {
              Value payload = nullptr;
              if (error->empty()) {
                try {
                  payload = result();
                } catch (...) {
                  *error = "Cannot deliver game result";
                }
              }
              if (!payload)
                payload = str(c, error->c_str());
              JSObjectCallAsFunction(c, error->empty() ? resolve : reject,
                                     nullptr, 1, &payload, nullptr);
            }
            JSValueUnprotect(c, resolve);
            JSValueUnprotect(c, reject);
          });
    } catch (...) {
      queued = false;
    }
    if (!queued) {
      JSValueUnprotect(c, resolve);
      JSValueUnprotect(c, reject);
      throw Error("Game queue unavailable");
    }
    ++pending;
    return promise;
  }
  Value audioResult(Context c, const AudioClip &clip) {
    auto num = [&](double n) { return JSValueMakeNumber(c, n); };
    auto obj = JSObjectMake(c, nullptr, nullptr);
    ++decoded;
    auto id = JSObjectMake(c, nullptr, nullptr);
    set(c, id, "rate", num(clip.rate));
    if (clip.stream) {
      auto token = std::make_unique<EncodedAudio>(clip.stream);
      auto handle = JSObjectMake(c, streamClass(), token.get());
      if (!handle) throw Error("Cannot retain audio");
      token.release();
      set(c, id, "stream", handle);
      log("[INFO] streaming audio frames=" + std::to_string(clip.frames));
    } else set(c, id, "pcm",
        buffer(c, std::string((const char *)clip.samples.data(),
                              clip.samples.size() * 2)));
    set(c, obj, "id", id);
    set(c, obj, "sampleRate", num(clip.rate));
    set(c, obj, "length", num(clip.stream ? clip.frames : clip.samples.size() / 2));
    return obj;
  }
  Value call(const Args &a) {
    auto c = a.c;
    auto op = a.s(0);
    auto none = JSValueMakeNull(c);
    auto num = [&](double n) { return JSValueMakeNumber(c, n); };
    if (closing)
      throw Error("Game session closed");
    if (op == "mvCompress" && JSValueIsString(c, a[1])) {
      auto input = JSValueToStringCopy(c, a[1], nullptr);
      if (!input) throw Error("Missing save text");
      std::unique_ptr<std::remove_pointer_t<JSStringRef>, decltype(&JSStringRelease)>
          owner(input, &JSStringRelease);
      const auto n = JSStringGetLength(input);
      const auto units = JSStringGetCharactersPtr(input);
      if (!units && n) throw Error("Missing save characters");
      return str(c, mv_save_base64(units, n).c_str());
    }
    if (op == "manifest" && manifest)
      return buffer(c, manifest->to_json_string(false));
    if (op == "audioAsync" && workers) {
      auto data = bytes(c, a[1]);
      auto clip = std::make_shared<AudioClip>();
      return async(
          c,
          [this, clip, copy = std::make_shared<std::vector<uint8_t>>(data.begin(), data.end())] {
            // Short effects keep the inexpensive PCM path. Do not guess a
            // duration for files lacking container metadata.
            if (copy->size() >= 32768) {
              auto probe = open_audio_stream(copy, 48000);
              if (probe && (clip->frames = probe->duration_frames()) >= 48000 * 12 &&
                  clip->frames <= 48000ull * 86400) {
                clip->rate = 48000;
                clip->stream = copy;
                return;
              }
            }
            if (!audio.decode_memory(copy->data(), copy->size(), clip->samples,
                                     clip->rate) ||
                !clip->rate)
              throw Error("Audio decode failed");
          },
          [this, c, clip] { return audioResult(c, *clip); });
    }
    if (op == "engine")
      return str(c, engine.c_str());
    if (op == "exit") {
      done = true;
      return none;
    }
    if (op == "encode")
      return buffer(c, a.s(1));
    if (op == "decode") {
      auto b = bytes(c, a[1]);
      std::string copy((const char *)b.data(), b.size());
      return str(c, copy.c_str());
    }
    if (op == "log") {
      if (a.s(1).find("SceneManager exception:") != std::string::npos ||
          a.s(1).find("[FATAL]") != std::string::npos)
        failed = done = true;
      log(a.s(1));
      return none;
    }
    if (op == "form") {
      if (manifest && !manifest->runtime.enable_software_keyboard) return none;
      auto v = input.show_software_keyboard("", a.s(1),
                                            std::clamp(int(a.n(2)), 1, 500));
      return v ? str(c, v->c_str()) : none;
    }
    if (op == "font") {
      auto b = bytes(c, a[1]);
      return JSValueMakeBoolean(c, fonts.load_font_memory(b.data(), b.size()));
    }
    if (op == "audio") {
      auto b = bytes(c, a[1]);
      AudioClip clip;
      if (!audio.decode_memory(b.data(), b.size(), clip.samples, clip.rate) ||
          !clip.rate)
        throw Error("Audio decode failed");
      return audioResult(c, clip);
    }
    if (op == "streamStatus") {
      const auto state = audio.stream_status(a.n(1));
      if (state == IAudioEngine::StreamStatus::error) log("[ERROR] stream decode or seek failed");
      return JSValueMakeBoolean(c, state == IAudioEngine::StreamStatus::playing);
    }
    if (op == "stop") {
      audio.stop_voice(a.n(1));
      return none;
    }
    if (op == "play" || op == "update") {
      AudioPlayParams params{float(a.n(2)), float(a.n(3)), float(a.n(4))};
      const auto rate = op == "update" ? 48000. : number(c, get(c, a[1], "rate"));
      if (rate < 1 || rate > 192000)
        throw Error("Bad audio rate");
      params.loop = JSValueToBoolean(c, a[5]);
      params.loop_start_frames = std::max(0., a.n(6)) * rate;
      params.loop_length_frames = std::max(0., a.n(7) - a.n(6)) * rate;
      if (op == "update") {
        audio.update_voice(a.n(1), params);
        return none;
      }
      auto start = size_t(std::max(0., a.n(8)) * rate);
      const auto token = get(c, a[1], "stream");
      if (JSValueIsObjectOfClass(c, token, streamClass())) {
        auto source = static_cast<EncodedAudio *>(JSObjectGetPrivate(object(c, token)));
        if (!source || rate != 48000) throw Error("Invalid stream handle");
        const auto voice = audio.play_stream(*source, params, start, true);
        if (!voice) throw Error("Audio streaming unavailable or voice limit reached");
        return num(voice);
      }
      auto b = bytes(c, get(c, a[1], "pcm"));
      if (b.size() % 4 || start >= b.size() / 4)
        throw Error("Invalid audio start");
      std::vector<int16_t> pcm(b.size() / 2 - start * 2);
      memcpy(pcm.data(), b.data() + start * 4, pcm.size() * 2);
      return num(audio.play_pcm(std::move(pcm), rate, params));
    }
    const auto request = a.s(1);
    std::error_code ec;
    fs::path path;
    bool inSave = false;
    if (manifest) {
      const auto &game = manifest->game;
      auto under = [&](const std::string &dir) {
        return request == dir || request.starts_with(dir + "/");
      };
      inSave = under(game.save_path);
      const bool sidecar = request == std::string(paths::kGameConfigsDir) +
                                          "/" + game.id + ".keys.json";
      if (!inSave && !under(game.game_path) && !sidecar) {
        if (op == "read" || op == "stat" || op == "list")
          return none;
        throw Error("Outside game session");
      }
      const auto &base = inSave ? game.save_path : game.game_path;
      if (sidecar)
        path = paths::from_utf8(request);
      else
        path = checkedPath(
            paths::from_utf8(base),
            request.substr(base.size() + (request.size() > base.size())));
      if (inSave) {
        const auto rel =
            path.lexically_relative(saves->save_root()).generic_string();
        if (op == "mkdir") {
          fs::create_directories(path);
          return num(0);
        }
        if (op == "recover") {
          (void)saves->recover_all();
          return none;
        }
        if (rel == "." && op != "stat" && op != "list")
          throw Error("Expected save file");
        if (op == "write") {
          if (a.count == 2) {
            if (!saves->write_save(rel, {})) throw Error("Empty save failed");
            return none;
          }
          const auto data = bytes(c, a[2]);
          if (!saves->write_save(
                  rel,
                  {reinterpret_cast<const char *>(data.data()), data.size()}))
            throw Error("Save transaction failed");
          return none;
        }
        if (op == "remove") {
          if (!saves->remove_save(rel))
            throw Error("Save removal failed");
          return none;
        }
        if (op == "rename") {
          const auto target = a.s(2);
          if (!target.starts_with(game.save_path + "/") ||
              !fs::is_regular_file(path))
            throw Error("Invalid save rename");
          const auto dest = checkedPath(
              saves->save_root(), target.substr(game.save_path.size() + 1));
          fs::rename(path, dest);
          return none;
        }
      }
      if (op == "readAsync" && workers) {
        auto data = std::make_shared<std::optional<std::string>>();
        return async(
            c,
            [path, data] {
              std::error_code error;
              if (fs::is_regular_file(path, error))
                *data = readFile(path);
            },
            [c, data, none]() -> Value {
              return *data ? buffer(c, **data) : none;
            });
      }
    } else {
      if (request != "www" && !request.starts_with("www/") &&
          request != ".nxrpg-paths.json" && request != ".nxrpg-data" &&
          !request.starts_with(".nxrpg-data/"))
        return none;
      for (const auto &part : fs::path(request))
        if (!strcasecmp(part.c_str(), "save"))
          return none;
      path = checkedPath(root.parent_path(), request);
    }
    if (op == "read") {
      if (!fs::is_regular_file(path, ec))
        return none;
      return buffer(c, readFile(path));
    }
    if (op == "stat") {
      if (!fs::exists(path, ec))
        return none;
      auto o = JSObjectMake(c, nullptr, nullptr);
      bool dir = fs::is_directory(path, ec);
      set(c, o, "size", num(dir ? 0 : fs::file_size(path, ec)));
      set(c, o, "mode", num(dir ? 16384 : 32768));
      set(c, o, "mtime", num(0));
      return o;
    }
    if (op == "list") {
      if (!fs::is_directory(path, ec))
        return none;
      auto list = JSObjectMakeArray(c, 0, nullptr, nullptr);
      unsigned idx = 0;
      for (auto &entry : fs::directory_iterator(path)) {
        auto name = entry.path().filename().string();
        if (!strcasecmp(name.c_str(), ".nxrpg-save-txn") ||
            (!manifest && !strcasecmp(name.c_str(), "save")))
          continue;
#ifndef __SWITCH__
        if (entry.is_symlink())
          continue;
#endif
        auto o = JSObjectMake(c, nullptr, nullptr);
        set(c, o, "name", str(c, name.c_str()));
        set(c, o, "isDirectory", JSValueMakeBoolean(c, entry.is_directory()));
        set(c, o, "isFile", JSValueMakeBoolean(c, entry.is_regular_file()));
        JSObjectSetPropertyAtIndex(c, list, idx++, o, nullptr);
      }
      return list;
    }
    throw Error("Unknown host request");
  }
  static Value dispatch(Context c, Object fn, Object, size_t n, const Value v[],
                        Value *e) {
    try {
      return static_cast<Session *>(JSObjectGetPrivate(fn))->call({c, n, v});
    } catch (ScriptError ex) {
      *e = ex.value;
    } catch (const std::exception &ex) {
      *e = str(c, ex.what());
    } catch (...) {
      *e = str(c, "Native failure");
    }
    return JSValueMakeUndefined(c);
  }
};
} // namespace nxrpg::jsc_mvz::game
