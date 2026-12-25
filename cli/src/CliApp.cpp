#include "chronovault/cli/CliApp.hpp"

#include "chronovault/VaultService.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/platform/Platform.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace chronovault::cli {
namespace {

constexpr int kExitOk = 0;
constexpr int kExitError = 1;
constexpr int kExitUsage = 2;
constexpr int kExitAuth = 3;

int exit_code_for(ErrorCode c) noexcept {
    switch (c) {
        case ErrorCode::Ok: return kExitOk;
        case ErrorCode::InvalidArgument: return kExitUsage;
        case ErrorCode::PassphraseRequired:
        case ErrorCode::AuthenticationFailed:
            return kExitAuth;
        default:
            return kExitError;
    }
}

std::optional<std::int64_t> parse_i64(std::string_view s) noexcept {
    std::int64_t val = 0;
    const auto* end = s.data() + s.size();
    const auto [ptr, ec] = std::from_chars(s.data(), end, val);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return val;
}

std::string format_bytes(std::uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double val = static_cast<double>(bytes);
    std::size_t idx = 0;
    while (val >= 1024.0 && idx < 4) {
        val /= 1024.0;
        ++idx;
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(idx == 0 ? 0 : 2) << val << ' ' << kUnits[idx];
    return oss.str();
}

void print_help(std::ostream& out) {
    out << "ChronoVault - Local-First Content-Addressed Versioned Storage Engine\n\n"
        << "Usage:\n"
        << "  chronovault <command> [args] [options]\n\n"
        << "Commands:\n"
        << "  init <vault-dir>              Initialize a new storage vault\n"
        << "  add-source <dir>              Register a source directory\n"
        << "  remove-source <source-id>     Unregister a source directory\n"
        << "  sources                       List configured sources\n"
        << "  scan                          Scan source directory for changes\n"
        << "  snapshot [--name <n>]         Create full or incremental snapshot\n"
        << "  snapshots                     List committed snapshots\n"
        << "  inspect <snapshot-id>         Inspect snapshot entries & Merkle root\n"
        << "  diff <snap-a> <snap-b>        Compare two snapshots\n"
        << "  history <relative-path>       Show historical versions of a file\n"
        << "  restore <snap-id> --destination <dir>  Restore files/snapshot\n"
        << "  verify [--snapshot <id>]      Verify Merkle tree & chunk integrity\n"
        << "  stats                         Display deduplication & storage metrics\n"
        << "  gc                            Reclaim unreferenced & orphan chunks\n"
        << "  recover                       Inspect and recover interrupted operations\n"
        << "  status                        Show comprehensive vault status\n\n"
        << "Global Options:\n"
        << "  --vault <dir>                 Vault path (default: current directory or CHRONOVAULT_VAULT)\n"
        << "  --passphrase <pw>             Passphrase for encrypted vault (or CHRONOVAULT_PASSPHRASE)\n"
        << "  --json                        Emit machine-readable JSON output\n"
        << "  -h, --help                    Show this help message\n";
}

int emit_error(const Error& err, bool json_mode, std::ostream& out, std::ostream& err_out) {
    if (json_mode) {
        out << nlohmann::json{
                   {"ok", false},
                   {"error", {{"code", std::string(error_code_name(err.code))},
                              {"message", err.message},
                              {"context", err.context}}},
               }.dump(2)
            << '\n';
    } else {
        err_out << "Error [" << error_code_name(err.code) << "]: " << err.message;
        if (!err.context.empty()) {
            err_out << " (" << err.context << ")";
        }
        err_out << '\n';
    }
    return exit_code_for(err.code);
}

std::filesystem::path resolve_vault_dir(const std::optional<std::string>& explicit_vault) {
    if (explicit_vault.has_value() && !explicit_vault->empty()) {
        return platform::utf8_to_path(*explicit_vault);
    }
    if (const char* env = std::getenv("CHRONOVAULT_VAULT"); env != nullptr && *env != '\0') {
        return platform::utf8_to_path(env);
    }
    return std::filesystem::current_path();
}

std::optional<std::string> resolve_passphrase(const std::optional<std::string>& explicit_pw) {
    if (explicit_pw.has_value()) {
        return explicit_pw;
    }
    if (const char* env = std::getenv("CHRONOVAULT_PASSPHRASE"); env != nullptr && *env != '\0') {
        return std::string(env);
    }
    return std::nullopt;
}

}  // namespace

int CliApp::run(
    std::span<const std::string_view> args,
    std::ostream& out,
    std::ostream& err) {
    if (args.size() < 2) {
        print_help(out);
        return kExitUsage;
    }

    bool json_mode = false;
    std::optional<std::string> vault_arg;
    std::optional<std::string> passphrase_arg;
    std::optional<std::string> name_arg;
    std::optional<std::string> dest_arg;
    std::optional<std::string> path_arg;
    std::optional<std::string> conflict_arg;
    std::optional<std::int64_t> source_id_arg;
    std::optional<std::int64_t> snapshot_id_arg;
    std::optional<std::uint32_t> workers_arg;
    std::optional<int> level_arg;
    bool encrypt_flag = false;
    bool fast_kdf_flag = false;
    bool ignore_hidden = false;
    bool fast_verify = false;
    bool no_verify_restore = false;
    bool strip_prefix = false;
    bool delete_snap = false;
    std::vector<std::string> excludes;
    std::vector<std::string> positional;

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view a = args[i];
        auto need_val = [&](std::string_view flag) -> std::optional<std::string> {
            if (i + 1 >= args.size()) {
                err << "Missing value for option " << flag << '\n';
                return std::nullopt;
            }
            return std::string(args[++i]);
        };

        if (a == "-h" || a == "--help") {
            print_help(out);
            return kExitOk;
        } else if (a == "--json") {
            json_mode = true;
        } else if (a == "--encrypt") {
            encrypt_flag = true;
        } else if (a == "--interactive-kdf") {
            fast_kdf_flag = true;
        } else if (a == "--ignore-hidden") {
            ignore_hidden = true;
        } else if (a == "--fast") {
            fast_verify = true;
        } else if (a == "--no-verify") {
            no_verify_restore = true;
        } else if (a == "--strip-prefix") {
            strip_prefix = true;
        } else if (a == "--delete") {
            delete_snap = true;
        } else if (a == "--vault") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            vault_arg = std::move(*v);
        } else if (a == "--passphrase") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            passphrase_arg = std::move(*v);
        } else if (a == "--name") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            name_arg = std::move(*v);
        } else if (a == "--destination" || a == "--dest") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            dest_arg = std::move(*v);
        } else if (a == "--path") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            path_arg = std::move(*v);
        } else if (a == "--conflict") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            conflict_arg = std::move(*v);
        } else if (a == "--exclude") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            excludes.push_back(std::move(*v));
        } else if (a == "--source") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            auto id = parse_i64(*v);
            if (!id) {
                err << "Invalid source ID: " << *v << '\n';
                return kExitUsage;
            }
            source_id_arg = *id;
        } else if (a == "--snapshot") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            auto id = parse_i64(*v);
            if (!id) {
                err << "Invalid snapshot ID: " << *v << '\n';
                return kExitUsage;
            }
            snapshot_id_arg = *id;
        } else if (a == "--workers") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            auto n = parse_i64(*v);
            if (!n || *n < 0) {
                err << "Invalid worker count: " << *v << '\n';
                return kExitUsage;
            }
            workers_arg = static_cast<std::uint32_t>(*n);
        } else if (a == "--level") {
            auto v = need_val(a);
            if (!v) return kExitUsage;
            auto n = parse_i64(*v);
            if (!n) {
                err << "Invalid compression level: " << *v << '\n';
                return kExitUsage;
            }
            level_arg = static_cast<int>(*n);
        } else if (!a.empty() && a.front() == '-') {
            err << "Unknown option: " << a << '\n';
            return kExitUsage;
        } else {
            positional.emplace_back(a);
        }
    }

    if (positional.empty()) {
        print_help(out);
        return kExitUsage;
    }

    const std::string& cmd = positional[0];
    const auto passphrase = resolve_passphrase(passphrase_arg);
    const std::optional<std::string_view> pw_view =
        passphrase.has_value() ? std::optional<std::string_view>(*passphrase) : std::nullopt;

    if (cmd == "init") {
        if (positional.size() < 2 && !vault_arg.has_value()) {
            return emit_error(
                Error{ErrorCode::InvalidArgument, "init requires a vault directory path", {}},
                json_mode, out, err);
        }
        const std::filesystem::path target_vault =
            positional.size() >= 2 ? platform::utf8_to_path(positional[1]) : resolve_vault_dir(vault_arg);

        VaultSettings settings;
        settings.encrypted = encrypt_flag;
        if (level_arg.has_value()) settings.compression.level = *level_arg;
        if (workers_arg.has_value()) settings.worker_count = *workers_arg;

        auto vault = VaultService::init_vault(target_vault, settings, pw_view, fast_kdf_flag);
        if (!vault.has_value()) {
            return emit_error(vault.error(), json_mode, out, err);
        }

        if (json_mode) {
            out << nlohmann::json{
                       {"ok", true},
                       {"vault_root", platform::path_to_utf8((*vault)->vault_root())},
                       {"encrypted", (*vault)->is_encrypted()},
                   }.dump(2)
                << '\n';
        } else {
            out << "Initialized ChronoVault at " << platform::path_to_utf8((*vault)->vault_root())
                << ((*vault)->is_encrypted() ? " [encrypted: XChaCha20-Poly1305 + Argon2id]" : "")
                << '\n';
        }
        return kExitOk;
    }

    const auto vault_dir = resolve_vault_dir(vault_arg);
    auto vault_res = VaultService::open_vault(vault_dir, pw_view);
    if (!vault_res.has_value()) {
        return emit_error(vault_res.error(), json_mode, out, err);
    }
    auto& vault = **vault_res;

    auto resolve_target_source = [&]() -> Result<std::int64_t> {
        if (source_id_arg.has_value()) {
            return *source_id_arg;
        }
        auto srcs = vault.list_sources();
        if (!srcs.has_value()) return std::unexpected(srcs.error());
        if (srcs->empty()) {
            return fail(ErrorCode::NotFound, "No source directories registered; run add-source first");
        }
        return srcs->front().id;
    };

    if (cmd == "add-source") {
        if (positional.size() < 2) {
            return emit_error(Error{ErrorCode::InvalidArgument, "add-source requires a directory path", {}},
                              json_mode, out, err);
        }
        auto res = vault.add_source(platform::utf8_to_path(positional[1]), excludes, ignore_hidden);
        if (!res.has_value()) return emit_error(res.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{{"ok", true}, {"source_id", res->id}, {"root_path", res->root_path}}.dump(2) << '\n';
        } else {
            out << "Added source #" << res->id << ": " << res->root_path << '\n';
        }
        return kExitOk;
    }

    if (cmd == "remove-source") {
        if (positional.size() < 2) {
            return emit_error(Error{ErrorCode::InvalidArgument, "remove-source requires <source-id>", {}},
                              json_mode, out, err);
        }
        const auto sid = parse_i64(positional[1]);
        if (!sid) {
            return emit_error(Error{ErrorCode::InvalidArgument, "Invalid source ID", positional[1]},
                              json_mode, out, err);
        }
        auto res = vault.remove_source(*sid);
        if (!res.has_value()) return emit_error(res.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{{"ok", true}, {"removed_source_id", *sid}}.dump(2) << '\n';
        } else {
            out << "Removed source #" << *sid << '\n';
        }
        return kExitOk;
    }

    if (cmd == "sources") {
        auto srcs = vault.list_sources();
        if (!srcs.has_value()) return emit_error(srcs.error(), json_mode, out, err);
        if (json_mode) {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& s : *srcs) {
                arr.push_back({{"id", s.id}, {"root_path", s.root_path}, {"exclusions", s.exclusions}});
            }
            out << nlohmann::json{{"ok", true}, {"sources", arr}}.dump(2) << '\n';
        } else if (srcs->empty()) {
            out << "No sources configured.\n";
        } else {
            for (const auto& s : *srcs) {
                out << "[" << s.id << "] " << s.root_path << '\n';
            }
        }
        return kExitOk;
    }

    if (cmd == "scan") {
        auto sid = resolve_target_source();
        if (!sid.has_value()) return emit_error(sid.error(), json_mode, out, err);
        auto res = vault.scan_source(*sid);
        if (!res.has_value()) return emit_error(res.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", true},
                       {"root_path", platform::path_to_utf8(res->root_path)},
                       {"files", res->stats.files_scanned},
                       {"dirs", res->stats.dirs_scanned},
                       {"unchanged", res->stats.unchanged_files},
                       {"changed_or_new", res->stats.changed_or_new_files},
                       {"deleted", res->stats.deleted_files},
                       {"total_bytes", res->stats.total_bytes},
                       {"duration_ms", res->stats.duration_ms},
                   }.dump(2)
                << '\n';
        } else {
            out << "Scan complete: " << res->stats.files_scanned << " files, "
                << res->stats.dirs_scanned << " dirs, "
                << res->stats.changed_or_new_files << " changed/new, "
                << res->stats.unchanged_files << " unchanged, "
                << res->stats.deleted_files << " deleted ("
                << format_bytes(res->stats.total_bytes) << ", "
                << res->stats.duration_ms << " ms)\n";
        }
        return kExitOk;
    }

    if (cmd == "snapshot") {
        auto sid = resolve_target_source();
        if (!sid.has_value()) return emit_error(sid.error(), json_mode, out, err);
        auto res = vault.create_snapshot(*sid, name_arg.value_or(""), false, workers_arg);
        if (!res.has_value()) return emit_error(res.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", true},
                       {"snapshot_id", res->snapshot.id},
                       {"name", res->snapshot.name},
                       {"merkle_root", res->snapshot.merkle_root ? digest_to_hex(*res->snapshot.merkle_root) : ""},
                       {"files", res->snapshot.total_files},
                       {"logical_bytes", res->snapshot.logical_bytes},
                       {"unique_bytes", res->snapshot.unique_bytes},
                       {"deduplicated_bytes", res->dedup_stats.deduplicated_bytes},
                       {"duration_ms", res->duration_ms},
                   }.dump(2)
                << '\n';
        } else {
            out << "Created snapshot #" << res->snapshot.id << " (" << res->snapshot.name << ")\n"
                << "  Files:       " << res->snapshot.total_files
                << " (reused unchanged: " << res->reused_unchanged_files << ")\n"
                << "  Logical:     " << format_bytes(res->snapshot.logical_bytes) << '\n'
                << "  Stored new:  " << format_bytes(res->snapshot.unique_bytes) << '\n'
                << "  Dedup saved: " << format_bytes(res->dedup_stats.deduplicated_bytes) << '\n'
                << "  Merkle root: "
                << (res->snapshot.merkle_root ? digest_to_hex(*res->snapshot.merkle_root) : "") << '\n'
                << "  Duration:    " << res->duration_ms << " ms\n";
        }
        return kExitOk;
    }

    if (cmd == "snapshots") {
        auto snaps = vault.list_snapshots();
        if (!snaps.has_value()) return emit_error(snaps.error(), json_mode, out, err);
        if (json_mode) {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& s : *snaps) {
                arr.push_back({
                    {"id", s.id},
                    {"name", s.name},
                    {"parent_id", s.parent_id ? nlohmann::json(*s.parent_id) : nlohmann::json(nullptr)},
                    {"files", s.total_files},
                    {"logical_bytes", s.logical_bytes},
                    {"unique_bytes", s.unique_bytes},
                    {"created_at", s.created_at},
                    {"merkle_root", s.merkle_root ? digest_to_hex(*s.merkle_root) : ""},
                });
            }
            out << nlohmann::json{{"ok", true}, {"snapshots", arr}}.dump(2) << '\n';
        } else if (snaps->empty()) {
            out << "No snapshots found.\n";
        } else {
            for (const auto& s : *snaps) {
                out << "#" << s.id << "  " << s.name
                    << "  files=" << s.total_files
                    << "  logical=" << format_bytes(s.logical_bytes)
                    << "  new=" << format_bytes(s.unique_bytes) << '\n';
            }
        }
        return kExitOk;
    }

    if (cmd == "inspect") {
        if (positional.size() < 2) {
            return emit_error(Error{ErrorCode::InvalidArgument, "inspect requires <snapshot-id>", {}},
                              json_mode, out, err);
        }
        const auto id = parse_i64(positional[1]);
        if (!id) {
            return emit_error(Error{ErrorCode::InvalidArgument, "Invalid snapshot ID", positional[1]},
                              json_mode, out, err);
        }
        if (delete_snap) {
            auto dr = vault.delete_snapshot(*id);
            if (!dr.has_value()) return emit_error(dr.error(), json_mode, out, err);
            out << (json_mode ? nlohmann::json{{"ok", true}, {"deleted", *id}}.dump(2)
                              : ("Deleted snapshot #" + std::to_string(*id)))
                << '\n';
            return kExitOk;
        }
        auto insp = vault.inspect_snapshot(*id);
        if (!insp.has_value()) return emit_error(insp.error(), json_mode, out, err);
        if (json_mode) {
            nlohmann::json entries_j = nlohmann::json::array();
            for (const auto& e : insp->entries) {
                entries_j.push_back({
                    {"path", e.relative_path},
                    {"type", e.entry_type},
                    {"size", e.size_bytes},
                    {"file_merkle", e.file_merkle ? digest_to_hex(*e.file_merkle) : ""},
                });
            }
            out << nlohmann::json{
                       {"ok", true},
                       {"id", insp->snapshot.id},
                       {"name", insp->snapshot.name},
                       {"merkle_root", insp->snapshot.merkle_root ? digest_to_hex(*insp->snapshot.merkle_root) : ""},
                       {"entries", entries_j},
                   }.dump(2)
                << '\n';
        } else {
            out << "Snapshot #" << insp->snapshot.id << " (" << insp->snapshot.name << ")\n"
                << "Root:   " << insp->snapshot.root_path << '\n'
                << "Merkle: " << (insp->snapshot.merkle_root ? digest_to_hex(*insp->snapshot.merkle_root) : "") << '\n'
                << "Entries (" << insp->entries.size() << "):\n";
            for (const auto& e : insp->entries) {
                const char kind = e.entry_type == 2 ? 'D' : (e.entry_type == 3 ? 'L' : 'F');
                out << "  [" << kind << "] " << e.relative_path << " (" << format_bytes(e.size_bytes) << ")\n";
            }
        }
        return kExitOk;
    }

    if (cmd == "diff") {
        if (positional.size() < 3) {
            return emit_error(Error{ErrorCode::InvalidArgument, "diff requires <snapshot-a> <snapshot-b>", {}},
                              json_mode, out, err);
        }
        const auto a = parse_i64(positional[1]);
        const auto b = parse_i64(positional[2]);
        if (!a || !b) {
            return emit_error(Error{ErrorCode::InvalidArgument, "Invalid snapshot ID in diff", {}},
                              json_mode, out, err);
        }
        auto d = vault.compare_snapshots(*a, *b);
        if (!d.has_value()) return emit_error(d.error(), json_mode, out, err);
        if (json_mode) {
            auto map_vec = [](const std::vector<DiffEntry>& v) {
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& x : v) arr.push_back({{"path", x.relative_path}, {"old_size", x.old_size}, {"new_size", x.new_size}});
                return arr;
            };
            out << nlohmann::json{
                       {"ok", true},
                       {"added", map_vec(d->added)},
                       {"removed", map_vec(d->removed)},
                       {"modified", map_vec(d->modified)},
                       {"unchanged_count", d->unchanged_count},
                   }.dump(2)
                << '\n';
        } else {
            out << "Diff #" << *a << " -> #" << *b << " (unchanged: " << d->unchanged_count << ")\n";
            for (const auto& x : d->added) out << "  + " << x.relative_path << '\n';
            for (const auto& x : d->modified) out << "  ~ " << x.relative_path << '\n';
            for (const auto& x : d->removed) out << "  - " << x.relative_path << '\n';
        }
        return kExitOk;
    }

    if (cmd == "history") {
        if (positional.size() < 2) {
            return emit_error(Error{ErrorCode::InvalidArgument, "history requires <relative-path>", {}},
                              json_mode, out, err);
        }
        auto hist = vault.file_history(positional[1]);
        if (!hist.has_value()) return emit_error(hist.error(), json_mode, out, err);
        if (json_mode) {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& h : *hist) {
                arr.push_back({
                    {"snapshot_id", h.snapshot_id},
                    {"snapshot_name", h.snapshot_name},
                    {"size_bytes", h.size_bytes},
                    {"mtime_ns", h.mtime_ns},
                    {"file_merkle", h.file_merkle ? digest_to_hex(*h.file_merkle) : ""},
                });
            }
            out << nlohmann::json{{"ok", true}, {"versions", arr}}.dump(2) << '\n';
        } else {
            for (const auto& h : *hist) {
                out << "snap #" << h.snapshot_id << " (" << h.snapshot_name << ")  "
                    << format_bytes(h.size_bytes) << '\n';
            }
        }
        return kExitOk;
    }

    if (cmd == "restore") {
        if (positional.size() < 2 || !dest_arg.has_value()) {
            return emit_error(
                Error{ErrorCode::InvalidArgument, "restore requires <snapshot-id> --destination <dir>", {}},
                json_mode, out, err);
        }
        const auto sid = parse_i64(positional[1]);
        if (!sid) {
            return emit_error(Error{ErrorCode::InvalidArgument, "Invalid snapshot ID", positional[1]},
                              json_mode, out, err);
        }
        RestoreOptions ropts;
        ropts.snapshot_id = *sid;
        ropts.destination_dir = platform::utf8_to_path(*dest_arg);
        ropts.target_relative_path = path_arg.value_or("");
        ropts.verify_after_restore = !no_verify_restore;
        ropts.strip_target_prefix = strip_prefix;
        if (conflict_arg.has_value()) {
            if (*conflict_arg == "abort") ropts.conflict_policy = ConflictPolicy::Abort;
            else if (*conflict_arg == "skip") ropts.conflict_policy = ConflictPolicy::Skip;
            else if (*conflict_arg == "overwrite") ropts.conflict_policy = ConflictPolicy::Overwrite;
            else if (*conflict_arg == "rename") ropts.conflict_policy = ConflictPolicy::Rename;
            else {
                return emit_error(Error{ErrorCode::InvalidArgument, "Invalid conflict policy", *conflict_arg},
                                  json_mode, out, err);
            }
        }

        auto rep = vault.restore(ropts);
        if (!rep.has_value()) return emit_error(rep.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", true},
                       {"files_restored", rep->files_restored},
                       {"dirs_created", rep->dirs_created},
                       {"bytes_restored", rep->bytes_restored},
                       {"verified_files", rep->verified_files},
                       {"skipped_conflicts", rep->skipped_conflicts},
                       {"renamed_conflicts", rep->renamed_conflicts},
                       {"duration_ms", rep->duration_ms},
                   }.dump(2)
                << '\n';
        } else {
            out << "Restored snapshot #" << rep->snapshot_id << ": "
                << rep->files_restored << " files (" << format_bytes(rep->bytes_restored)
                << "), verified " << rep->verified_files << ", " << rep->duration_ms << " ms\n";
        }
        return kExitOk;
    }

    if (cmd == "verify") {
        if (snapshot_id_arg.has_value()) {
            auto rep = vault.verify_snapshot(*snapshot_id_arg, !fast_verify);
            if (!rep.has_value()) return emit_error(rep.error(), json_mode, out, err);
            if (json_mode) {
                nlohmann::json issues = nlohmann::json::array();
                for (const auto& iss : rep->issues) {
                    issues.push_back({{"path", iss.relative_path}, {"chunk", iss.chunk_hex}, {"detail", iss.detail}});
                }
                out << nlohmann::json{{"ok", rep->passed}, {"files_checked", rep->files_checked},
                                      {"chunks_checked", rep->chunks_checked}, {"issues", issues}}.dump(2)
                    << '\n';
            } else {
                out << "Verification " << (rep->passed ? "PASSED" : "FAILED")
                    << " (files=" << rep->files_checked << ", chunks=" << rep->chunks_checked
                    << ", issues=" << rep->issues.size() << ")\n";
            }
            return rep->passed ? kExitOk : kExitError;
        }
        auto rep = vault.verify_vault(!fast_verify);
        if (!rep.has_value()) return emit_error(rep.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", rep->passed},
                       {"snapshots_checked", rep->snapshots_checked},
                       {"files_checked", rep->total_files_checked},
                       {"unique_chunks_checked", rep->total_unique_chunks_checked},
                       {"total_issues", rep->total_issues},
                       {"duration_ms", rep->duration_ms},
                   }.dump(2)
                << '\n';
        } else {
            out << "Vault verification " << (rep->passed ? "PASSED" : "FAILED")
                << " (" << rep->snapshots_checked << " snapshots, "
                << rep->total_unique_chunks_checked << " unique chunks, "
                << rep->total_issues << " issues, " << rep->duration_ms << " ms)\n";
        }
        return rep->passed ? kExitOk : kExitError;
    }

    if (cmd == "stats" || cmd == "status") {
        auto st = vault.status();
        if (!st.has_value()) return emit_error(st.error(), json_mode, out, err);
        const auto& s = st->storage_stats;
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", true},
                       {"vault_root", platform::path_to_utf8(st->vault_root)},
                       {"encrypted", st->settings.encrypted},
                       {"unlocked", st->unlocked},
                       {"sources", st->sources.size()},
                       {"snapshots", s.total_snapshots},
                       {"unique_chunks", s.unique_chunks},
                       {"physical_bytes", s.physical_bytes},
                       {"chunk_raw_bytes", s.chunk_raw_bytes},
                       {"total_logical_bytes", s.total_logical_bytes},
                       {"unreferenced_chunks", s.unreferenced_chunks},
                       {"needs_recovery", st->recovery_diagnosis.needs_recovery()},
                   }.dump(2)
                << '\n';
        } else {
            out << "ChronoVault: " << platform::path_to_utf8(st->vault_root) << '\n'
                << "  Encrypted:      " << (st->settings.encrypted ? "yes" : "no") << '\n'
                << "  Sources:        " << st->sources.size() << '\n'
                << "  Snapshots:      " << s.total_snapshots << '\n'
                << "  Unique chunks:  " << s.unique_chunks << " (unreferenced: " << s.unreferenced_chunks << ")\n"
                << "  Logical data:   " << format_bytes(s.total_logical_bytes) << '\n'
                << "  Physical disk:  " << format_bytes(s.physical_bytes) << '\n'
                << "  Recovery state: " << (st->recovery_diagnosis.needs_recovery() ? "RECOVERY NEEDED" : "CLEAN") << '\n';
        }
        return kExitOk;
    }

    if (cmd == "gc") {
        auto rep = vault.run_gc();
        if (!rep.has_value()) return emit_error(rep.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", true},
                       {"unreferenced_db_chunks_removed", rep->unreferenced_db_chunks_removed},
                       {"orphan_disk_chunks_removed", rep->orphan_disk_chunks_removed},
                       {"bytes_reclaimed", rep->bytes_reclaimed},
                       {"duration_ms", rep->duration_ms},
                   }.dump(2)
                << '\n';
        } else {
            out << "GC complete: removed " << rep->unreferenced_db_chunks_removed
                << " unreferenced chunk(s) and " << rep->orphan_disk_chunks_removed
                << " orphan(s), reclaimed " << format_bytes(rep->bytes_reclaimed) << '\n';
        }
        return kExitOk;
    }

    if (cmd == "recover") {
        auto rep = vault.run_recovery(true);
        if (!rep.has_value()) return emit_error(rep.error(), json_mode, out, err);
        if (json_mode) {
            out << nlohmann::json{
                       {"ok", rep->missing_referenced_chunks.empty()},
                       {"interrupted_operations_rolled_back", rep->interrupted_operations_rolled_back},
                       {"staging_snapshots_rolled_back", rep->staging_snapshots_rolled_back},
                       {"temp_files_purged", rep->temp_files_purged},
                       {"ref_count_mismatches_repaired", rep->ref_count_mismatches_repaired},
                       {"orphan_disk_chunks_removed", rep->orphan_disk_chunks_removed},
                       {"actions", rep->actions},
                   }.dump(2)
                << '\n';
        } else {
            out << "Recovery complete (" << rep->actions.size() << " action(s)):\n";
            for (const auto& act : rep->actions) {
                out << "  - " << act << '\n';
            }
        }
        return kExitOk;
    }

    return emit_error(Error{ErrorCode::InvalidArgument, "Unknown command: " + cmd, {}},
                      json_mode, out, err);
}

}  // namespace chronovault::cli
