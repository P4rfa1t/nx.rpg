#include "jsc_mvz/v8_runtime.hpp"

#include "v8_runtime_internal.hpp"
#include "v8_runtime_prelude.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(NXRPG_HAS_SWITCH_V8)
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
void horizon_mman_set_code_budget(unsigned int wasm_headroom_mb, unsigned int unused_flags);
void horizon_mman_teardown(void);
}
#endif

namespace nxrpg::jsc_mvz {

#if defined(NXRPG_HAS_SWITCH_V8)
void sync_external_memory(WebGameRuntime::Impl* rt, bool force_zero) {
  if (!rt || !rt->isolate) return;
  rt->ext_mem_dirty = false;
  const std::size_t live = (!force_zero && rt->sys.pixel_pool) ? rt->sys.pixel_pool->stats().used_bytes : 0;
  if (live > rt->reported_ext_bytes) {
    rt->ext_mem.Increase(rt->isolate, live - rt->reported_ext_bytes);
    rt->reported_ext_bytes = live;
  } else if (live < rt->reported_ext_bytes) {
    rt->ext_mem.Decrease(rt->isolate, rt->reported_ext_bytes - live);
    rt->reported_ext_bytes = live;
  }
}

namespace {

struct DeferredWorkerTask {
  double due_sec = 0.0;
  std::unique_ptr<v8::Task> task;
};

/// Wraps V8's single-threaded DefaultPlatform so any accidental V8 internal call
/// to PostTaskOnWorkerThreadImpl / PostDelayedTaskOnWorkerThreadImpl (such as
/// MemoryPool::PostDelayedReleaseTask) is safely queued for Core 0 instead of
/// dereferencing a null worker_threads_task_runner_ on Horizon.
class HorizonSafePlatform final : public v8::Platform {
 public:
  explicit HorizonSafePlatform(v8::Platform* inner) : inner_(inner) {}

  void drain_due_worker_tasks() {
    std::vector<std::unique_ptr<v8::Task>> ready;
    const double now = inner_->MonotonicallyIncreasingTime();
    {
      std::lock_guard<std::mutex> lock(mu_);
      auto it = tasks_.begin();
      while (it != tasks_.end()) {
        if (it->due_sec <= now) {
          ready.push_back(std::move(it->task));
          it = tasks_.erase(it);
        } else {
          ++it;
        }
      }
    }
    for (auto& t : ready) {
      if (t) t->Run();
    }
  }

  void clear_worker_tasks() {
    std::lock_guard<std::mutex> lock(mu_);
    tasks_.clear();
  }

  v8::PageAllocator* GetPageAllocator() override { return inner_->GetPageAllocator(); }
  v8::ThreadIsolatedAllocator* GetThreadIsolatedAllocator() override { return inner_->GetThreadIsolatedAllocator(); }
  std::size_t GetZeroSegmentSize() override { return inner_->GetZeroSegmentSize(); }
  void OnCriticalMemoryPressure() override { inner_->OnCriticalMemoryPressure(); }
  int NumberOfWorkerThreads() override { return 0; }
  std::shared_ptr<v8::TaskRunner> GetForegroundTaskRunner(v8::Isolate* iso, v8::TaskPriority p) override {
    return inner_->GetForegroundTaskRunner(iso, p);
  }
  bool IdleTasksEnabled(v8::Isolate* iso) override { return inner_->IdleTasksEnabled(iso); }
  double MonotonicallyIncreasingTime() override { return inner_->MonotonicallyIncreasingTime(); }
  double CurrentClockTimeMillis() override { return inner_->CurrentClockTimeMillis(); }
  std::int64_t CurrentClockTimeMilliseconds() override { return inner_->CurrentClockTimeMilliseconds(); }
  double CurrentClockTimeMillisecondsHighResolution() override {
    return inner_->CurrentClockTimeMillisecondsHighResolution();
  }
  v8::TracingController* GetTracingController() override { return inner_->GetTracingController(); }
  std::unique_ptr<v8::JobHandle> CreateJobImpl(
      v8::TaskPriority priority,
      std::unique_ptr<v8::JobTask> job_task,
      const v8::SourceLocation& location) override {
    return inner_->CreateJob(priority, std::move(job_task), location);
  }
  void PostTaskOnWorkerThreadImpl(
      v8::TaskPriority,
      std::unique_ptr<v8::Task> task,
      const v8::SourceLocation&) override {
    if (!task) return;
    std::lock_guard<std::mutex> lock(mu_);
    tasks_.push_back({inner_->MonotonicallyIncreasingTime(), std::move(task)});
  }
  void PostDelayedTaskOnWorkerThreadImpl(
      v8::TaskPriority,
      std::unique_ptr<v8::Task> task,
      double delay_in_seconds,
      const v8::SourceLocation&) override {
    if (!task) return;
    std::lock_guard<std::mutex> lock(mu_);
    tasks_.push_back({inner_->MonotonicallyIncreasingTime() + std::max(0.0, delay_in_seconds), std::move(task)});
  }

 private:
  v8::Platform* inner_;
  std::mutex mu_;
  std::vector<DeferredWorkerTask> tasks_;
};

std::uint64_t monotonic_ns() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

void append_runtime_log(const std::filesystem::path& path, std::string_view line) {
  if (path.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream ofs(path, std::ios::binary | std::ios::app);
  if (ofs) {
    ofs.write(line.data(), static_cast<std::streamsize>(line.size()));
    ofs.put('\n');
  }
}

std::string normalize_slashes(std::string s) {
  for (char& c : s) {
    if (c == '\\') c = '/';
  }
  while (s.size() > 1 && s.back() == '/' && s[s.size() - 2] != ':') {
    s.pop_back();
  }
  return s;
}

bool read_file_bytes(const std::string& path, std::vector<std::uint8_t>& out) {
  out.clear();
  std::FILE* fp = std::fopen(path.c_str(), "rb");
  if (!fp) return false;
  if (std::fseek(fp, 0, SEEK_END) != 0) {
    std::fclose(fp);
    return false;
  }
  const long sz = std::ftell(fp);
  if (sz < 0) {
    std::fclose(fp);
    return false;
  }
  if (std::fseek(fp, 0, SEEK_SET) != 0) {
    std::fclose(fp);
    return false;
  }
  out.resize(static_cast<std::size_t>(sz));
  if (sz > 0) {
    const std::size_t got = std::fread(out.data(), 1, static_cast<std::size_t>(sz), fp);
    out.resize(got);
  }
  std::fclose(fp);
  return true;
}

bool write_file_bytes(const std::string& path, const std::uint8_t* data, std::size_t len, bool append) {
  std::error_code ec;
  const std::filesystem::path p(path);
  if (!p.parent_path().empty()) {
    std::filesystem::create_directories(p.parent_path(), ec);
  }
  std::FILE* fp = std::fopen(path.c_str(), append ? "ab" : "wb");
  if (!fp) return false;
  const bool ok = (len == 0) || (std::fwrite(data, 1, len, fp) == len);
  if (ok) {
    std::fflush(fp);
  }
  std::fclose(fp);
  return ok;
}

bool write_file_atomic_fallback(const std::string& path, const std::uint8_t* data, std::size_t len) {
  std::error_code ec;
  const std::filesystem::path p(path);
  if (!p.parent_path().empty()) {
    std::filesystem::create_directories(p.parent_path(), ec);
  }
  const std::string tmp = path + ".tmp";
  std::FILE* fp = std::fopen(tmp.c_str(), "wb");
  if (!fp) return false;
  bool ok = (len == 0) || (std::fwrite(data, 1, len, fp) == len);
  if (ok) {
    std::fflush(fp);
    const int fd = fileno(fp);
    if (fd >= 0) (void)fsync(fd);
  }
  std::fclose(fp);
  if (!ok) {
    std::remove(tmp.c_str());
    return false;
  }
  if (std::rename(tmp.c_str(), path.c_str()) != 0) {
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
      std::remove(tmp.c_str());
      return false;
    }
  }
  return true;
}

std::string relative_save_name(const std::filesystem::path& save_root, const std::string& target_path) {
  if (save_root.empty()) return {};
  const std::string root_norm = normalize_slashes(save_root.string());
  const std::string target_norm = normalize_slashes(target_path);
  if (root_norm.empty() || target_norm.size() <= root_norm.size() + 1) return {};
  if (target_norm.compare(0, root_norm.size(), root_norm) != 0) return {};
  if (target_norm[root_norm.size()] != '/') return {};
  return target_norm.substr(root_norm.size() + 1);
}

v8::Local<v8::ArrayBuffer> make_array_buffer(v8::Isolate* iso, const std::uint8_t* data, std::size_t len) {
  auto ab = v8::ArrayBuffer::New(iso, len);
  if (len > 0 && data) {
    auto store = ab->GetBackingStore();
    if (store && store->Data()) {
      std::memcpy(store->Data(), data, len);
    }
  }
  return ab;
}

std::string format_v8_exception(v8::Isolate* iso, v8::Local<v8::Context> ctx, const v8::TryCatch& tc) {
  std::string msg = v8_str(iso, tc.Exception());
  v8::Local<v8::Message> m = tc.Message();
  if (!m.IsEmpty()) {
    const std::string file = v8_str(iso, m->GetScriptOrigin().ResourceName());
    const int line = m->GetLineNumber(ctx).FromMaybe(-1);
    if (!file.empty() && line >= 0) {
      msg = file + ":" + std::to_string(line) + ": " + msg;
    }
  }
  v8::Local<v8::Value> stack;
  if (tc.StackTrace(ctx).ToLocal(&stack)) {
    const std::string st = v8_str(iso, stack);
    if (!st.empty() && st != msg) {
      msg += "\n" + st;
    }
  }
  return msg;
}

// --- Core global bindings ---

void cb_now_ms(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto* rt = runtime_from_isolate(info.GetIsolate());
  const std::uint64_t now = monotonic_ns();
  const double ms = rt ? static_cast<double>(now - rt->start_time_ns) / 1e6 : 0.0;
  info.GetReturnValue().Set(v8::Number::New(info.GetIsolate(), ms));
}

void cb_log(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (info.Length() < 2) return;
  const int level = info[0]->Int32Value(iso->GetCurrentContext()).FromMaybe(0);
  const std::string msg = v8_str(iso, info[1]);
  const char* tag = level >= 2 ? "[JS-ERR]" : (level == 1 ? "[JS-WARN]" : "[JS]");
  std::fprintf(level >= 2 ? stderr : stdout, "%s %s\n", tag, msg.c_str());
  if (rt && level >= 1 && !rt->sys.log_path.empty()) {
    append_runtime_log(rt->sys.log_path, std::string(tag) + " " + msg);
  }
}

void cb_utf8_encode(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  v8::Local<v8::String> str;
  if (info.Length() < 1 || !info[0]->ToString(ctx).ToLocal(&str)) {
    auto ab = v8::ArrayBuffer::New(iso, 0);
    info.GetReturnValue().Set(v8::Uint8Array::New(ab, 0, 0));
    return;
  }
  const std::string utf8 = v8_str(iso, str);
  auto ab = make_array_buffer(iso, reinterpret_cast<const std::uint8_t*>(utf8.data()), utf8.size());
  info.GetReturnValue().Set(v8::Uint8Array::New(ab, 0, utf8.size()));
}

void cb_utf8_decode(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 1) {
    info.GetReturnValue().Set(v8::String::Empty(iso));
    return;
  }
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  if (!extract_v8_bytes(info[0], ptr, len) || !ptr || len == 0) {
    info.GetReturnValue().Set(v8::String::Empty(iso));
    return;
  }
  info.GetReturnValue().Set(
      to_v8_str(iso, std::string_view(reinterpret_cast<const char*>(ptr), len)));
}

void cb_create_webgl2(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt) return;
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  if (!rt->webgl_obj.IsEmpty()) {
    info.GetReturnValue().Set(rt->webgl_obj.Get(iso));
    return;
  }
  auto gl = create_webgl2_context_object(rt, iso, ctx);
  rt->webgl_obj.Reset(iso, gl);
  rt->webgl_active = true;
  info.GetReturnValue().Set(gl);
}

// --- Switch.* namespace bindings ---

void cb_sw_read_file_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 1) {
    info.GetReturnValue().SetNull();
    return;
  }
  const std::string path = v8_str(iso, info[0]);
  std::vector<std::uint8_t> bytes;
  if (!read_file_bytes(path, bytes)) {
    info.GetReturnValue().SetNull();
    return;
  }
  info.GetReturnValue().Set(make_array_buffer(iso, bytes.data(), bytes.size()));
}

void cb_sw_read_file_async(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);

  v8::Local<v8::Promise::Resolver> resolver;
  if (!v8::Promise::Resolver::New(ctx).ToLocal(&resolver)) return;
  info.GetReturnValue().Set(resolver->GetPromise());

  const std::string path = info.Length() >= 1 ? v8_str(iso, info[0]) : std::string{};
  if (!rt || !rt->sys.workers) {
    std::vector<std::uint8_t> bytes;
    if (read_file_bytes(path, bytes)) {
      (void)resolver->Resolve(ctx, make_array_buffer(iso, bytes.data(), bytes.size()));
    } else {
      (void)resolver->Resolve(ctx, v8::Null(iso));
    }
    return;
  }

  const std::uint64_t pid = rt->next_promise_id++;
  rt->pending_promises.emplace(pid, v8::Global<v8::Promise::Resolver>(iso, resolver));

  auto result_buf = std::make_shared<std::vector<std::uint8_t>>();
  auto ok_flag = std::make_shared<bool>(false);

  const bool submitted = rt->sys.workers->submit(
      [path, result_buf, ok_flag]() {
        *ok_flag = read_file_bytes(path, *result_buf);
      },
      [rt, pid, result_buf, ok_flag]() {
        auto it = rt->pending_promises.find(pid);
        if (it == rt->pending_promises.end()) return;
        v8::Isolate* i = rt->isolate;
        if (!i) {
          rt->pending_promises.erase(it);
          return;
        }
        v8::HandleScope hs(i);
        v8::Local<v8::Context> c = rt->context.Get(i);
        v8::Context::Scope cs(c);
        v8::Local<v8::Promise::Resolver> res = it->second.Get(i);
        rt->pending_promises.erase(it);
        if (*ok_flag) {
          (void)res->Resolve(c, make_array_buffer(i, result_buf->data(), result_buf->size()));
        } else {
          (void)res->Resolve(c, v8::Null(i));
        }
      });

  if (!submitted) {
    rt->pending_promises.erase(pid);
    std::vector<std::uint8_t> bytes;
    if (read_file_bytes(path, bytes)) {
      (void)resolver->Resolve(ctx, make_array_buffer(iso, bytes.data(), bytes.size()));
    } else {
      (void)resolver->Resolve(ctx, v8::Null(iso));
    }
  }
}

void cb_sw_write_file_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 2) return;
  const std::string path = v8_str(iso, info[0]);
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  std::string text;
  if (!extract_v8_bytes(info[1], ptr, len)) {
    text = v8_str(iso, info[1]);
    ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    len = text.size();
  }
  if (!write_file_bytes(path, ptr, len, false)) {
    iso->ThrowError(to_v8_str(iso, "writeFileSync failed: " + path));
  }
}

void cb_sw_append_file_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 2) return;
  const std::string path = v8_str(iso, info[0]);
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  std::string text;
  if (!extract_v8_bytes(info[1], ptr, len)) {
    text = v8_str(iso, info[1]);
    ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    len = text.size();
  }
  (void)write_file_bytes(path, ptr, len, true);
}

void cb_sw_write_save_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (info.Length() < 2) return;
  const std::string path = v8_str(iso, info[0]);
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  std::string text;
  if (!extract_v8_bytes(info[1], ptr, len)) {
    text = v8_str(iso, info[1]);
    ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    len = text.size();
  }

  bool ok = false;
  if (rt && rt->sys.saves) {
    const std::string rel = relative_save_name(rt->sys.save_root, path);
    if (!rel.empty()) {
      ok = rt->sys.saves->write_save(
          rel, std::string_view(reinterpret_cast<const char*>(ptr), len));
    }
  }
  if (!ok) {
    ok = write_file_atomic_fallback(path, ptr, len);
  }
  if (!ok) {
    iso->ThrowError(to_v8_str(iso, "nxrpgWriteSaveSync failed: " + path));
  }
}

void cb_sw_recover_save_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.saves || info.Length() < 1) return;
  const std::string path = v8_str(iso, info[0]);
  if (!relative_save_name(rt->sys.save_root, path).empty()) {
    (void)rt->sys.saves->recover_all();
  }
}

void cb_sw_rename_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 2) return;
  const std::string from = v8_str(iso, info[0]);
  const std::string to = v8_str(iso, info[1]);
  if (std::rename(from.c_str(), to.c_str()) != 0) {
    iso->ThrowError(to_v8_str(iso, "renameSync failed: " + from + " -> " + to));
  }
}

void cb_sw_remove_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 1) return;
  const std::string path = v8_str(iso, info[0]);
  std::error_code ec;
  std::filesystem::remove_all(path, ec);
}

void cb_sw_mkdir_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  if (info.Length() < 1) {
    info.GetReturnValue().Set(v8::Integer::New(iso, -1));
    return;
  }
  const std::string path = v8_str(iso, info[0]);
  std::error_code ec;
  std::filesystem::create_directories(path, ec);
  info.GetReturnValue().Set(v8::Integer::New(iso, ec ? -1 : 0));
}

void cb_sw_stat_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  if (info.Length() < 1) {
    info.GetReturnValue().SetNull();
    return;
  }
  const std::string path = v8_str(iso, info[0]);
  struct stat st {};
  if (stat(path.c_str(), &st) != 0) {
    info.GetReturnValue().SetNull();
    return;
  }
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, to_v8_str(iso, "size"), v8::Number::New(iso, static_cast<double>(st.st_size)));
  (void)obj->Set(ctx, to_v8_str(iso, "mtime"), v8::Number::New(iso, static_cast<double>(st.st_mtime) * 1000.0));
  (void)obj->Set(ctx, to_v8_str(iso, "mode"), v8::Integer::NewFromUnsigned(iso, static_cast<std::uint32_t>(st.st_mode)));
  info.GetReturnValue().Set(obj);
}

void cb_sw_read_dir_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  if (info.Length() < 1) {
    info.GetReturnValue().SetNull();
    return;
  }
  const std::string path = v8_str(iso, info[0]);
  DIR* dir = opendir(path.c_str());
  if (!dir) {
    info.GetReturnValue().SetNull();
    return;
  }
  std::vector<std::string> names;
  while (struct dirent* ent = readdir(dir)) {
    if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
    names.emplace_back(ent->d_name);
  }
  closedir(dir);

  auto arr = v8::Array::New(iso, static_cast<int>(names.size()));
  for (std::size_t i = 0; i < names.size(); ++i) {
    (void)arr->Set(ctx, static_cast<std::uint32_t>(i), to_v8_str(iso, names[i]));
  }
  info.GetReturnValue().Set(arr);
}

void cb_sw_read_dir_entries_sync(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  if (info.Length() < 1) {
    info.GetReturnValue().SetNull();
    return;
  }
  const std::string path = normalize_slashes(v8_str(iso, info[0]));
  DIR* dir = opendir(path.c_str());
  if (!dir) {
    info.GetReturnValue().SetNull();
    return;
  }
  struct Entry {
    std::string name;
    bool is_file = false;
    bool is_dir = false;
  };
  std::vector<Entry> entries;
  while (struct dirent* ent = readdir(dir)) {
    if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
    Entry e{};
    e.name = ent->d_name;
#if defined(DT_DIR) && defined(DT_REG)
    if (ent->d_type == DT_DIR) {
      e.is_dir = true;
    } else if (ent->d_type == DT_REG) {
      e.is_file = true;
    } else
#endif
    {
      struct stat st {};
      const std::string full = path + "/" + e.name;
      if (stat(full.c_str(), &st) == 0) {
        e.is_dir = S_ISDIR(st.st_mode);
        e.is_file = S_ISREG(st.st_mode);
      }
    }
    entries.push_back(std::move(e));
  }
  closedir(dir);

  auto arr = v8::Array::New(iso, static_cast<int>(entries.size()));
  auto k_name = to_v8_str(iso, "name");
  auto k_file = to_v8_str(iso, "isFile");
  auto k_dir = to_v8_str(iso, "isDirectory");
  for (std::size_t i = 0; i < entries.size(); ++i) {
    auto obj = v8::Object::New(iso);
    (void)obj->Set(ctx, k_name, to_v8_str(iso, entries[i].name));
    (void)obj->Set(ctx, k_file, v8::Boolean::New(iso, entries[i].is_file));
    (void)obj->Set(ctx, k_dir, v8::Boolean::New(iso, entries[i].is_dir));
    (void)arr->Set(ctx, static_cast<std::uint32_t>(i), obj);
  }
  info.GetReturnValue().Set(arr);
}

void cb_sw_add_game_font_fallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.fonts || info.Length() < 2) return;
  const std::string label = v8_str(iso, info[0]);
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  if (extract_v8_bytes(info[1], ptr, len) && ptr && len > 0) {
    (void)rt->sys.fonts->load_font_memory(ptr, len, label);
  }
}

void cb_sw_nxrpg_form(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || !rt->sys.window) {
    info.GetReturnValue().SetUndefined();
    return;
  }
  const std::string initial = info.Length() >= 1 ? v8_str(iso, info[0]) : std::string{};
  const int max_len = info.Length() >= 2 ? info[1]->Int32Value(ctx).FromMaybe(32) : 32;
  const auto res = rt->sys.window->show_software_keyboard(
      "Input", initial, static_cast<std::uint32_t>(max_len > 0 ? max_len : 32));
  if (res.has_value()) {
    info.GetReturnValue().Set(to_v8_str(iso, *res));
  } else {
    info.GetReturnValue().SetNull();
  }
}

void cb_sw_set_next_load(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || info.Length() < 1) return;
  rt->next_load_path = v8_str(iso, info[0]);
  rt->next_load_argv = info.Length() >= 2 ? v8_str(iso, info[1]) : rt->next_load_path;
}

void cb_sw_exit(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto* rt = runtime_from_isolate(info.GetIsolate());
  if (rt) rt->exit_requested = true;
}

void cb_sw_set_show_fps(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto* rt = runtime_from_isolate(info.GetIsolate());
  if (rt && info.Length() >= 1) {
    rt->show_fps = info[0]->BooleanValue(info.GetIsolate());
  }
}

void cb_sw_memory_usage(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  v8::Local<v8::Context> ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  v8::HeapStatistics hs;
  iso->GetHeapStatistics(&hs);

  const auto heap = GeneralHeap::stats();
  const auto pool = (rt && rt->sys.pixel_pool) ? rt->sys.pixel_pool->stats() : PoolStats{};

  std::size_t img_bytes = 0;
  std::size_t canvas_bytes = 0;
  std::size_t pcm_bytes = 0;
  if (rt) {
    for (const auto& kv : rt->images) img_bytes += kv.second->image.byte_size;
    for (const auto& kv : rt->canvases) canvas_bytes += kv.second->byte_size;
    for (const auto& kv : rt->audio_buffers) pcm_bytes += kv.second.pcm.size() * sizeof(std::int16_t);
  }
  const auto gstats = (rt && rt->sys.gfx) ? rt->sys.gfx->stats() : GfxFrameStats{};

  auto obj = v8::Object::New(iso);
  auto set_num = [&](std::string_view k, double v) {
    (void)obj->Set(ctx, to_v8_str(iso, k), v8::Number::New(iso, v));
  };
  set_num("usedHeapSize", static_cast<double>(hs.used_heap_size()));
  set_num("totalHeapSize", static_cast<double>(hs.total_heap_size()));
  set_num("heapSizeLimit", static_cast<double>(hs.heap_size_limit()));
  set_num("externalMemory", static_cast<double>(hs.external_memory()));
  set_num("nativeHeapUsed", static_cast<double>(heap.mapped_bytes + pool.used_bytes));
  set_num("nativeHeapTotal", static_cast<double>(heap.mapped_peak_bytes + pool.capacity_bytes));
  set_num("heapCommitted", static_cast<double>(heap.mapped_bytes + pool.capacity_bytes));
  (void)obj->Set(ctx, to_v8_str(iso, "heapDynamic"), v8::Boolean::New(iso, true));
  set_num("presents", static_cast<double>(gstats.presents));
  set_num("partialUploads", static_cast<double>(rt ? rt->gl_partial_uploads : 0));
  set_num("savedRowBytes", static_cast<double>(rt ? rt->gl_saved_row_bytes : 0));
  set_num("imageBytes", static_cast<double>(img_bytes));
  set_num("canvasBytes", static_cast<double>(canvas_bytes));
  set_num("imagePeakBytes", static_cast<double>(pool.peak_used_bytes));
  set_num("canvasPeakBytes", static_cast<double>(pool.peak_used_bytes));
  set_num("imageCloses", static_cast<double>(rt ? rt->image_closes : 0));
  set_num("imageRetiredBytes", static_cast<double>(rt ? rt->retired_image_bytes : 0));
  set_num("skiaBytes", static_cast<double>(canvas_bytes));
  set_num("pcmBytes", static_cast<double>(pcm_bytes));
  set_num("idleSlices", static_cast<double>(rt ? rt->idle_slices : 0));
  info.GetReturnValue().Set(obj);
}

}  // namespace

WebGameRuntime::WebGameRuntime(WebRuntimeSubsystems sys)
    : impl_(std::make_unique<Impl>(std::move(sys))) {}

WebGameRuntime::~WebGameRuntime() {
  shutdown();
}

bool WebGameRuntime::initialize(bool enable_wasm) {
  if (impl_->initialized) return true;
  impl_->start_time_ns = monotonic_ns();

  horizon_mman_set_code_budget(enable_wasm ? 32u : 0u, 0u);
  v8::V8::SetFlagsFromString("--single-threaded --no-memory-pool");
  impl_->inner_platform =
      v8::platform::NewSingleThreadedDefaultPlatform(v8::platform::IdleTaskSupport::kEnabled);
  if (!impl_->inner_platform) return false;
  impl_->platform = std::make_unique<HorizonSafePlatform>(impl_->inner_platform.get());

  v8::V8::InitializePlatform(impl_->platform.get());
  v8::V8::Initialize();

  impl_->ab_allocator.reset(v8::ArrayBuffer::Allocator::NewDefaultAllocator());
  v8::Isolate::CreateParams params;
  params.array_buffer_allocator = impl_->ab_allocator.get();
  params.constraints.ConfigureDefaultsFromHeapSize(0, 512ULL * 1024 * 1024);

  impl_->isolate = v8::Isolate::New(params);
  if (!impl_->isolate) {
    shutdown();
    return false;
  }
  impl_->isolate->SetData(0, impl_.get());

  {
    v8::Isolate::Scope iso_scope(impl_->isolate);
    v8::HandleScope handle_scope(impl_->isolate);
    v8::Local<v8::Context> ctx = v8::Context::New(impl_->isolate);
    if (ctx.IsEmpty()) {
      shutdown();
      return false;
    }
    impl_->context.Reset(impl_->isolate, ctx);
    v8::Context::Scope ctx_scope(ctx);

    impl_->k_gl_id.Reset(impl_->isolate, to_v8_str(impl_->isolate, "__glId"));
    impl_->k_gl_loc.Reset(impl_->isolate, to_v8_str(impl_->isolate, "__glLoc"));
    impl_->k_img_id.Reset(impl_->isolate, to_v8_str(impl_->isolate, "__imgId"));
    impl_->k_canvas_id.Reset(impl_->isolate, to_v8_str(impl_->isolate, "__canvasId"));

    v8::Local<v8::Object> global = ctx->Global();
    set_fn(impl_->isolate, ctx, global, "__nx_now_ms", cb_now_ms);
    set_fn(impl_->isolate, ctx, global, "__nx_log", cb_log);
    set_fn(impl_->isolate, ctx, global, "__nx_utf8_encode", cb_utf8_encode);
    set_fn(impl_->isolate, ctx, global, "__nx_utf8_decode", cb_utf8_decode);
    set_fn(impl_->isolate, ctx, global, "__nx_create_webgl2", cb_create_webgl2);

    // Switch.* namespace expected by cores/nxjs-mvz/shim/
    v8::Local<v8::Object> sw = v8::Object::New(impl_->isolate);
    set_fn(impl_->isolate, ctx, sw, "readFileSync", cb_sw_read_file_sync);
    set_fn(impl_->isolate, ctx, sw, "readFile", cb_sw_read_file_async);
    set_fn(impl_->isolate, ctx, sw, "writeFileSync", cb_sw_write_file_sync);
    set_fn(impl_->isolate, ctx, sw, "appendFileSync", cb_sw_append_file_sync);
    set_fn(impl_->isolate, ctx, sw, "nxrpgWriteSaveSync", cb_sw_write_save_sync);
    set_fn(impl_->isolate, ctx, sw, "nxrpgRecoverSaveSync", cb_sw_recover_save_sync);
    set_fn(impl_->isolate, ctx, sw, "renameSync", cb_sw_rename_sync);
    set_fn(impl_->isolate, ctx, sw, "removeSync", cb_sw_remove_sync);
    set_fn(impl_->isolate, ctx, sw, "mkdirSync", cb_sw_mkdir_sync);
    set_fn(impl_->isolate, ctx, sw, "statSync", cb_sw_stat_sync);
    set_fn(impl_->isolate, ctx, sw, "readDirSync", cb_sw_read_dir_sync);
    set_fn(impl_->isolate, ctx, sw, "readDirEntriesSync", cb_sw_read_dir_entries_sync);
    set_fn(impl_->isolate, ctx, sw, "addGameFontFallback", cb_sw_add_game_font_fallback);
    set_fn(impl_->isolate, ctx, sw, "nxrpgForm", cb_sw_nxrpg_form);
    set_fn(impl_->isolate, ctx, sw, "setNextLoad", cb_sw_set_next_load);
    set_fn(impl_->isolate, ctx, sw, "exit", cb_sw_exit);
    set_fn(impl_->isolate, ctx, sw, "setShowFps", cb_sw_set_show_fps);
    set_fn(impl_->isolate, ctx, sw, "memoryUsage", cb_sw_memory_usage);
    set_fn(impl_->isolate, ctx, sw, "nxrpgUtf8", cb_utf8_decode);
    (void)global->Set(ctx, to_v8_str(impl_->isolate, "Switch"), sw);

    install_canvas_image_audio_bindings(impl_.get(), impl_->isolate, ctx, global);
    install_webgl2_globals(impl_.get(), impl_->isolate, ctx, global);
  }

  impl_->initialized = true;

  std::string prelude_err;
  if (!run_script(kWebGameRuntimePrelude, "internal:prelude.js", &prelude_err)) {
    append_runtime_log(impl_->sys.log_path, "[FATAL] prelude failed: " + prelude_err);
    shutdown();
    return false;
  }

  {
    v8::Isolate::Scope iso_scope(impl_->isolate);
    v8::HandleScope handle_scope(impl_->isolate);
    v8::Local<v8::Context> ctx = impl_->context.Get(impl_->isolate);
    v8::Context::Scope ctx_scope(ctx);
    v8::Local<v8::Value> fn_val;
    if (ctx->Global()->Get(ctx, to_v8_str(impl_->isolate, "__nx_tick")).ToLocal(&fn_val) && fn_val->IsFunction()) {
      impl_->tick_fn.Reset(impl_->isolate, fn_val.As<v8::Function>());
    }
  }
  return true;
}

void WebGameRuntime::shutdown() {
  if (!impl_) return;
  impl_->pending_promises.clear();
  impl_->tick_fn.Reset();
  impl_->webgl_obj.Reset();
  impl_->k_gl_id.Reset();
  impl_->k_gl_loc.Reset();
  impl_->k_img_id.Reset();
  impl_->k_canvas_id.Reset();

  if (impl_->screen_blit_tex != 0 && impl_->sys.gfx) {
    impl_->sys.gfx->destroy_texture(impl_->screen_blit_tex);
    impl_->screen_blit_tex = 0;
  }

  if (impl_->sys.pixel_pool) {
    for (auto& kv : impl_->images) {
      kv.second->weak_ref.Reset();
      release_decoded_image(kv.second->image, *impl_->sys.pixel_pool);
    }
    for (auto& kv : impl_->canvases) {
      kv.second->weak_ref.Reset();
#if defined(NXRPG_HAS_SKIA)
      kv.second->surface.reset();
#endif
      if (kv.second->pixels) {
        impl_->sys.pixel_pool->deallocate(kv.second->pixels);
        kv.second->pixels = nullptr;
      }
    }
  }
  impl_->images.clear();
  impl_->canvases.clear();
  impl_->audio_buffers.clear();
  impl_->gl_tex_last_serial.clear();
  impl_->gl_tex_dims.clear();
  sync_external_memory(impl_.get(), true);

  if (impl_->platform) {
    static_cast<HorizonSafePlatform*>(impl_->platform.get())->clear_worker_tasks();
  }
  if (impl_->isolate) {
    impl_->context.Reset();
    impl_->isolate->Dispose();
    impl_->isolate = nullptr;
  }
  if (impl_->platform) {
    v8::V8::Dispose();
    v8::V8::DisposePlatform();
    impl_->platform.reset();
    impl_->inner_platform.reset();
  }
  impl_->ab_allocator.reset();
  if (impl_->initialized) {
    horizon_mman_teardown();
  }
  impl_->initialized = false;
}

bool WebGameRuntime::run_script(
    std::string_view source_utf8,
    std::string_view source_url,
    std::string* out_error) {
  if (!impl_->initialized || !impl_->isolate) {
    if (out_error) *out_error = "WebGameRuntime not initialized";
    return false;
  }
  v8::Isolate::Scope iso_scope(impl_->isolate);
  v8::HandleScope handle_scope(impl_->isolate);
  v8::Local<v8::Context> ctx = impl_->context.Get(impl_->isolate);
  v8::Context::Scope ctx_scope(ctx);
  v8::TryCatch tc(impl_->isolate);

  v8::ScriptOrigin origin(to_v8_str(impl_->isolate, source_url.empty() ? "script.js" : source_url));
  v8::Local<v8::String> src = to_v8_str(impl_->isolate, source_utf8);
  v8::Local<v8::Script> script;
  if (!v8::Script::Compile(ctx, src, &origin).ToLocal(&script)) {
    const std::string err = format_v8_exception(impl_->isolate, ctx, tc);
    if (out_error) *out_error = err;
    append_runtime_log(impl_->sys.log_path, "[FATAL] JS compile error: " + err);
    return false;
  }
  v8::Local<v8::Value> res;
  if (!script->Run(ctx).ToLocal(&res)) {
    const std::string err = format_v8_exception(impl_->isolate, ctx, tc);
    if (out_error) *out_error = err;
    append_runtime_log(impl_->sys.log_path, "[FATAL] JS runtime error: " + err);
    return false;
  }
  impl_->isolate->PerformMicrotaskCheckpoint();
  if (tc.HasCaught()) {
    const std::string err = format_v8_exception(impl_->isolate, ctx, tc);
    if (out_error) *out_error = err;
    append_runtime_log(impl_->sys.log_path, "[FATAL] JS microtask error: " + err);
    return false;
  }
  return true;
}

WebRuntimeFrameResult WebGameRuntime::tick_frame(const InputFrameState& input, double now_ms) {
  WebRuntimeFrameResult out{};
  if (!impl_->initialized || !impl_->isolate) return out;

  impl_->latest_input = input;
  impl_->drew_this_frame = false;

  {
    v8::Isolate::Scope iso_scope(impl_->isolate);
    v8::HandleScope handle_scope(impl_->isolate);
    v8::Local<v8::Context> ctx = impl_->context.Get(impl_->isolate);
    v8::Context::Scope ctx_scope(ctx);

    // 0. Apply any deferred external memory updates from GC weak callbacks safely outside GC
    if (impl_->ext_mem_dirty) {
      sync_external_memory(impl_.get());
    }

    // 1. Pump completed Core 1/2 async reads, image decodes, and audio decodes on Core 0
    if (impl_->sys.workers) {
      (void)impl_->sys.workers->pump_completions(64);
    }
    impl_->isolate->PerformMicrotaskCheckpoint();

    // 2. Call JS __nx_tick(nowMs, buttons, lx, ly, touchCount, tx0, ty0, tx1, ty1)
    if (!impl_->tick_fn.IsEmpty()) {
      v8::TryCatch tc(impl_->isolate);
      v8::Local<v8::Function> fn = impl_->tick_fn.Get(impl_->isolate);
      v8::Local<v8::Value> argv[9] = {
          v8::Number::New(impl_->isolate, now_ms),
          v8::Number::New(impl_->isolate, static_cast<double>(input.buttons_held & 0xFFFFFFFFULL)),
          v8::Number::New(impl_->isolate, static_cast<double>(input.left_stick_x)),
          v8::Number::New(impl_->isolate, static_cast<double>(input.left_stick_y)),
          v8::Integer::NewFromUnsigned(impl_->isolate, input.touch_count),
          v8::Number::New(impl_->isolate, static_cast<double>(input.touch_x[0])),
          v8::Number::New(impl_->isolate, static_cast<double>(input.touch_y[0])),
          v8::Number::New(impl_->isolate, static_cast<double>(input.touch_x[1])),
          v8::Number::New(impl_->isolate, static_cast<double>(input.touch_y[1])),
      };
      (void)fn->Call(ctx, ctx->Global(), 9, argv);
      if (tc.HasCaught()) {
        append_runtime_log(impl_->sys.log_path, "[JS-ERR] tick: " + format_v8_exception(impl_->isolate, ctx, tc));
      }
    }

    // 3. Drain microtasks, deferred V8 worker tasks, & platform tasks
    if (impl_->platform) {
      static_cast<HorizonSafePlatform*>(impl_->platform.get())->drain_due_worker_tasks();
    }
    if (impl_->inner_platform) {
      while (v8::platform::PumpMessageLoop(impl_->inner_platform.get(), impl_->isolate)) {
      }
    }
    impl_->isolate->PerformMicrotaskCheckpoint();
  }

  // 4. If running in pure 2D screen mode (screen.getContext('2d')), upload & blit screen canvas
  if (!impl_->webgl_active && impl_->screen_canvas_id != 0 && impl_->sys.gfx) {
    auto it = impl_->canvases.find(impl_->screen_canvas_id);
    if (it != impl_->canvases.end() && it->second->pixels && it->second->width > 0 && it->second->height > 0) {
      auto& c = *it->second;
      if (impl_->screen_blit_tex == 0 || impl_->screen_blit_w != c.width || impl_->screen_blit_h != c.height) {
        if (impl_->screen_blit_tex != 0) impl_->sys.gfx->destroy_texture(impl_->screen_blit_tex);
        impl_->screen_blit_tex = impl_->sys.gfx->create_texture({c.width, c.height, PixelFormat::Rgba8Unorm, false});
        impl_->screen_blit_w = c.width;
        impl_->screen_blit_h = c.height;
        impl_->screen_blit_serial = 0;
      }
      if (impl_->screen_blit_tex != 0 && c.serial != impl_->screen_blit_serial) {
        TextureUploadRequest req{};
        req.texture_id = impl_->screen_blit_tex;
        req.source_serial = c.serial;
        req.pixels = c.pixels;
        req.byte_size = c.byte_size;
        req.stride_bytes = c.stride_bytes;
        if (impl_->sys.gfx->upload_texture(req)) {
          impl_->screen_blit_serial = c.serial;
          impl_->sys.gfx->begin_frame();
          (void)impl_->sys.gfx->blit_texture_to_screen(impl_->screen_blit_tex);
          impl_->drew_this_frame = true;
        }
      }
    }
  }

  out.exit_requested = impl_->exit_requested;
  out.drew_frame = impl_->drew_this_frame;
  out.next_load_path = impl_->next_load_path;
  out.next_load_argv = impl_->next_load_argv;
  return out;
}

void WebGameRuntime::run_idle_slice(std::uint32_t budget_us) {
  if (!impl_->initialized || !impl_->isolate || !impl_->inner_platform || budget_us == 0) return;
  v8::Isolate::Scope iso_scope(impl_->isolate);
  v8::platform::RunIdleTasks(
      impl_->inner_platform.get(), impl_->isolate, static_cast<double>(budget_us) * 1e-6);
  ++impl_->idle_slices;
}

bool WebGameRuntime::available() const noexcept { return true; }
bool WebGameRuntime::exit_requested() const noexcept { return impl_->exit_requested; }
const std::string& WebGameRuntime::next_load_path() const noexcept { return impl_->next_load_path; }
const std::string& WebGameRuntime::next_load_argv() const noexcept { return impl_->next_load_argv; }

#else
// Host build stub when switch-v8 is not present
struct WebGameRuntime::Impl {
  explicit Impl(WebRuntimeSubsystems) {}
  std::string empty;
};

WebGameRuntime::WebGameRuntime(WebRuntimeSubsystems sys)
    : impl_(std::make_unique<Impl>(std::move(sys))) {}
WebGameRuntime::~WebGameRuntime() = default;
bool WebGameRuntime::initialize(bool) { return false; }
void WebGameRuntime::shutdown() {}
bool WebGameRuntime::run_script(std::string_view, std::string_view, std::string* err) {
  if (err) *err = "WebGameRuntime unavailable on host build";
  return false;
}
WebRuntimeFrameResult WebGameRuntime::tick_frame(const InputFrameState&, double) { return {}; }
void WebGameRuntime::run_idle_slice(std::uint32_t) {}
bool WebGameRuntime::available() const noexcept { return false; }
bool WebGameRuntime::exit_requested() const noexcept { return false; }
const std::string& WebGameRuntime::next_load_path() const noexcept { return impl_->empty; }
const std::string& WebGameRuntime::next_load_argv() const noexcept { return impl_->empty; }
#endif

}  // namespace nxrpg::jsc_mvz
