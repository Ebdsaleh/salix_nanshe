#include "Startup.h"
#include <core/GenerationTurn.h>
#include <engine/llama/Granite33TextChat.h>
#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif

namespace interop {
using namespace core;
const char *reason(Start code) noexcept {
    static constexpr const char *labels[] = {
        "file_missing",      "file_type",         "file_read",      "gguf_header",
        "gguf_metadata",     "profile_mismatch",  "context_size",   "backend_unavailable",
        "cuda_unavailable",  "telemetry_unknown", "weight_budget",  "ram_reservation",
        "memory_pressure",   "device_budget",     "load_cancelled", "load_deadline",
        "allocation_failed", "model_load",        "vocabulary",     "context_load",
        "asset_changed",     "startup_internal"};
    constexpr auto first = static_cast<unsigned>(Start::Missing);
    static_assert(sizeof(labels) / sizeof(*labels) == static_cast<unsigned>(Start::Internal) - first + 1);
    const unsigned index = static_cast<unsigned>(code) - first;
    return index < sizeof(labels) / sizeof(*labels) ? labels[index] : "unconfirmed";
}
void Startup::check() const {
    demand(!cancelled || !cancelled(), Start::Cancelled);
    demand(SteadyMonoClock{}.now_ms() < deadline, Start::Timeout);
}
CapSample capacity(Id now) {
    auto s = sample_host(now);
#ifdef __linux__
    // Constrain the host sample when the process has a visible finite cgroup-v2 limit.
    auto read = [](const char *path, Id &value) {
        std::ifstream f(path);
        char b[32]{};
        if (!f.getline(b, sizeof b))
            return false;
        auto end = b + std::char_traits<char>::length(b);
        auto r = std::from_chars(b, end, value);
        return r.ec == std::errc{} && r.ptr == end;
    };
    Id maxBytes = 0, current = 0;
    if (read("/sys/fs/cgroup/memory.max", maxBytes)) {
        if (!read("/sys/fs/cgroup/memory.current", current))
            s.ram_available.reset();
        if (s.ram_available)
            s.ram_available = std::min(*s.ram_available, current >= maxBytes ? Id{0} : maxBytes - current);
        if (s.ram_total)
            s.ram_total = std::min(*s.ram_total, maxBytes);
    }
#endif
    return s;
}
Id Footprint::reservation() const {
    demand(bytes && bytes <= UINT64_MAX - scratch && kv <= UINT64_MAX - scratch - bytes, Start::Reservation);
    return bytes + kv + scratch;
}
LoadAdmission reserve(const ModelPolicy &policy, const Footprint &f, const CapSample &s, Id now) {
    auto limits = resources(policy);
    demand(!limits.max_ram_commit || f.bytes <= limits.max_ram_commit, Start::Weights);
    limits.max_ram_commit = Id(policy.ramMiB) << 20;
    demand(s.ram_available && sample_fresh(s, limits, now), Start::Telemetry);
    demand(!memory_pressure(s, limits, now), Start::Pressure);
    const auto charge = f.reservation();
    demand(!limits.max_ram_commit || charge <= limits.max_ram_commit, Start::Reservation);
    if (policy.gpuLayers && s.vram_free)
        demand(*s.vram_free > gpu_reserve(s, limits), Start::DeviceBudget);
    ModelFootprint need;
    need.file_bytes = f.bytes;
    need.weights_memory_mapped = false;
    need.kv_bytes = f.kv;
    need.scratch_bytes = f.scratch;
    auto admission = admit_model_load(s, limits, need, now);
    demand(admission.admit && admission.gpu_layers == int(policy.gpuLayers), Start::Reservation);
    return admission;
}

namespace {
// Bounded GGUF v2/v3 preflight. Do not allocate arrays or read tensor contents.
// The linked loader remains authoritative for tensor formats and model construction.
class Reader {
    std::ifstream stream;
    Id left;
    const Startup &startup;
    unsigned ops = 0;

  public:
    Reader(const std::filesystem::path &path, Id total, const Startup &s)
        : stream(path, std::ios::binary), left(std::min<Id>(total, 128ull << 20)), startup(s) {
        demand(stream.is_open(), Start::FileRead);
    }
    void take(Id n, char *out = nullptr) {
        if ((ops++ & 1023u) == 0)
            startup.check();
        demand(n <= left, Start::Metadata);
        left -= n;
        if (out)
            stream.read(out, static_cast<std::streamsize>(n));
        else if (n)
            stream.ignore(static_cast<std::streamsize>(n));
        demand(bool(stream) && !stream.eof(), Start::Metadata);
    }
    Id number(unsigned n = 8) {
        char v[8]{};
        take(n, v);
        Id value = 0;
        while (n)
            value = (value << 8) | static_cast<unsigned char>(v[--n]);
        return value;
    }
    std::string text(Id maximum) {
        const Id n = number();
        demand(n <= maximum, Start::Metadata);
        std::string s(static_cast<size_t>(n), '\0');
        take(n, s.data());
        demand(s.find('\0') == s.npos && valid_utf8(s), Start::Metadata);
        return s;
    }
    void skip(unsigned kind, Id count = 1) {
        constexpr unsigned widths[] = {1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8};
        demand(kind < 13 && kind != 9 && count <= 2000000, Start::Metadata);
        if (kind == 8) {
            for (Id i = 0; i < count; ++i) {
                const auto n = number();
                demand(n <= (1u << 20), Start::Metadata);
                take(n);
            }
        } else
            take(count * widths[kind]);
    }
};
} // namespace
Footprint inspect(const std::filesystem::path &path, const ModelPolicy &policy, const Startup &s) {
    s.check();
#ifdef _WIN32
    const auto drive = path.root_path().wstring();
    demand(path.is_absolute() && drive.size() == 3 && drive[1] == L':' &&
               GetDriveTypeW(drive.c_str()) == DRIVE_FIXED,
           Start::FileType);
    demand(path.native().find(L':', 2) == std::wstring::npos, Start::FileType);
    auto attrs = GetFileAttributesW(path.c_str());
    demand(attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_REPARSE_POINT), Start::FileType);
#endif
    std::error_code ec;
    auto st = std::filesystem::symlink_status(path, ec);
    demand(st.type() != std::filesystem::file_type::not_found, Start::Missing);
    demand(!ec, Start::FileRead);
    demand(std::filesystem::is_regular_file(st), Start::FileType);
    const Id bytes = std::filesystem::file_size(path, ec);
    demand(!ec, Start::FileRead);
    demand(bytes >= 24, Start::Header);
    demand(!policy.modelMiB || bytes <= (Id(policy.modelMiB) << 20), Start::Weights);
    Reader r(path, bytes, s);
    demand(r.number(4) == 0x46554747, Start::Header);
    const auto version = r.number(4);
    demand(version == 2 || version == 3, Start::Header);
    const auto tensors = r.number(), keys = r.number();
    demand(tensors && tensors <= 65536 && keys && keys <= 4096, Start::Metadata);
    std::map<std::string, unsigned> ints;
    std::set<std::string> names;
    std::string arch, base, templ;
    for (Id i = 0; i < keys; ++i) {
        const auto k = r.text(256);
        demand(!k.empty() && names.insert(k).second, Start::Metadata);
        const auto type = static_cast<unsigned>(r.number(4));
        if (k == "general.architecture" || k == "general.basename" || k == "tokenizer.chat_template") {
            demand(type == 8, Start::Metadata);
            auto value = r.text(k == "tokenizer.chat_template" ? 262144 : 256);
            if (k == "general.architecture")
                arch = value;
            else if (k == "general.basename")
                base = value;
            else
                templ = value;
        } else if (type == 4 || type == 2)
            ints[k] = static_cast<unsigned>(r.number(type == 4 ? 4 : 2));
        else if (type == 9) {
            const auto kind = static_cast<unsigned>(r.number(4));
            r.skip(kind, r.number());
        } else
            r.skip(type);
    }
    demand(!arch.empty() && !templ.empty(), Start::Metadata);
    demand(policy.qwen ? arch.rfind("qwen", 0) == 0
                       : nanshe::engine::llama::chat::supports_granite33_text_profile(arch, base, templ),
           Start::Profile);
    // A multi-file model would escape single-file weight charging.
    demand(!names.count("split.count") || ints["split.count"] == 1, Start::Metadata);
    auto get = [&](const std::string &key, unsigned fallback = 0) {
        const auto full = arch + "." + key;
        if (!names.count(full))
            return fallback;
        demand(ints.count(full) && ints[full], Start::Metadata);
        return ints[full];
    };
    unsigned train = get("context_length"), layers = get("block_count"), emb = get("embedding_length");
    demand(train >= 64 && train <= 16777216, Start::Context);
    unsigned heads = get("attention.head_count"), kvHeads = get("attention.head_count_kv", heads);
    demand(layers && layers <= 1024 && emb && emb <= 1048576 && heads && heads <= emb && emb % heads == 0 &&
               kvHeads && kvHeads <= heads,
           Start::Metadata);
    auto width = [&](const char *key) {
        Id n = Id(get(key, emb / heads)) * kvHeads;
        demand(n && n <= 1048576, Start::Metadata);
        return static_cast<unsigned>(n);
    };
    const auto kv =
        estimate_kv_bytes(layers, 2048, width("attention.key_length"), width("attention.value_length"));
    demand(kv && kv != UINT64_MAX, Start::Reservation);
    s.check();
    return {bytes, kv, train, layers, std::move(templ)};
}
} // namespace interop
