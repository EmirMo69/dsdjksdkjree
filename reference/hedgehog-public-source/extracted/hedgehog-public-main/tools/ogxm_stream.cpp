/**
 * ogxm_stream - read an OGXM stream (.ogxms): many v2 files back to back
 * (docs/documentation/OGXM_FORMAT_SPEC.md 2.6).
 *
 * Usage:
 *   ogxm_stream count    [--resync] [FILE]
 *   ogxm_stream verify   [--resync] [FILE]
 *   ogxm_stream split DIR [--resync] [FILE]
 *   ogxm_stream to-jsonl [--ogid] [--no-analysis] [--resync] [FILE]
 *
 * Reads FILE, or stdin when it is absent or `-`, so
 * `zstdcat dump.ogxms.zst | ogxm_stream to-jsonl` works. Every member is
 * validated as the standalone file it is (S1). A strict read stops at the
 * first invalid member; --resync skips to the next member that verifies with
 * a checksum (S5). Problems go to stderr, and any of them (an invalid member,
 * a skipped range, a truncated tail, a refused split) makes the exit status 1.
 */

#include "src/match/ogxm2_io.hpp"
#include "src/match/ogxm2_json.hpp"
#include "src/match/ogxm2_stream.hpp"

#include <json.hpp>

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>

using namespace ogxm::v2;

namespace {

const char* USAGE =
    "Usage: ogxm_stream <command> [options] [FILE]\n"
    "\n"
    "Commands:\n"
    "  count          members, bytes and shapes\n"
    "  verify         validate every member; exit 1 on any failure\n"
    "  split DIR      one .ogxm per member, named <site>_<match_ref>.ogxm when the\n"
    "                 match carries both, otherwise by its match digest; never\n"
    "                 overwrites\n"
    "  to-jsonl       one JSON projection per line, for pandas or jq. The\n"
    "                 projection is a view, not an interchange format (spec 3.5):\n"
    "                 exchange the .ogxm bytes\n"
    "\n"
    "Options:\n"
    "  --resync       after an invalid member, resume at the next member that\n"
    "                 verifies with a checksum instead of stopping\n"
    "  --ogid         to-jsonl: keep each ply's ogid_before / ogid_after\n"
    "  --no-analysis  to-jsonl: drop analysis, and Analysis-shape members\n"
    "\n"
    "FILE defaults to stdin.\n";

struct Options {
    std::string command;
    std::string dir;
    std::string input = "-";
    bool resync = false;
    bool ogid = false;
    bool no_analysis = false;
};

bool parse_args(int argc, char** argv, Options* o) {
    if (argc < 2) return false;
    o->command = argv[1];
    int i = 2;
    if (o->command == "split") {
        if (argc < 3) return false;
        o->dir = argv[i++];
    } else if (o->command != "count" && o->command != "verify" && o->command != "to-jsonl") {
        return false;
    }
    bool have_input = false;
    for (; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--resync") o->resync = true;
        else if (a == "--ogid" && o->command == "to-jsonl") o->ogid = true;
        else if (a == "--no-analysis" && o->command == "to-jsonl") o->no_analysis = true;
        else if (!have_input && (a == "-" || a.rfind("--", 0) != 0)) {
            o->input = a;
            have_input = true;
        } else {
            return false;
        }
    }
    return true;
}

std::string hex(const Digest& d) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) {
        s += digits[b >> 4];
        s += digits[b & 15];
    }
    return s;
}

// Reads the stream, handing each valid member to `on_member` and reporting
// every problem. Returns false when there was any.
bool drive(FILE* in, bool resync, const std::function<bool(const StreamReader::Event&)>& on_member) {
    StreamReader reader([in](uint8_t* dst, size_t cap) { return fread(dst, 1, cap, in); }, resync);
    bool clean = true;
    for (;;) {
        StreamReader::Event ev = reader.next();
        switch (ev.kind) {
            case StreamReader::Kind::END:
                if (ferror(in)) {
                    fprintf(stderr, "read error\n");
                    return false;
                }
                return clean;
            case StreamReader::Kind::MEMBER:
                if (!on_member(ev)) clean = false;
                break;
            case StreamReader::Kind::INVALID:
                fprintf(stderr, "invalid member at offset %" PRIu64 ": %s\n", ev.offset, error_name(ev.error));
                clean = false;
                break;
            case StreamReader::Kind::SKIPPED:
                fprintf(stderr, "skipped %" PRIu64 " bytes at offset %" PRIu64 "\n", ev.length, ev.offset);
                clean = false;
                break;
            case StreamReader::Kind::TRUNCATED:
                fprintf(stderr, "truncated: %" PRIu64 " trailing bytes at offset %" PRIu64
                        " are an incomplete member\n", ev.length, ev.offset);
                clean = false;
                break;
        }
    }
}

// The file name `split` gives a member: <site>_<match_ref>.ogxm, both being
// restricted to path-safe characters (spec 4), else its join digest.
std::string member_name(const StreamReader::Event& ev) {
    const auto& m = ev.file.mtch;
    if (m && m->site && m->match_ref) return *m->site + "_" + *m->match_ref + ".ogxm";
    Digest d{};
    if (join_digest(ev.bytes.data(), ev.bytes.size(), ev.file, &d) != Error::OK) return "";
    // Analysis-shape files of one match share its digest.
    return hex(d) + (ev.file.mtch ? "" : ".analysis") + ".ogxm";
}

bool split_member(const std::string& dir, const StreamReader::Event& ev) {
    const std::string name = member_name(ev);
    if (name.empty() || name.find('/') != std::string::npos) {
        fprintf(stderr, "member at offset %" PRIu64 ": no usable name\n", ev.offset);
        return false;
    }
    const std::string path = dir + "/" + name;
    FILE* out = fopen(path.c_str(), "wbx");  // x: refuse an existing file
    if (!out) {
        fprintf(stderr, "member at offset %" PRIu64 ": cannot create %s: %s\n", ev.offset, path.c_str(),
                strerror(errno));
        return false;
    }
    const bool ok = fwrite(ev.bytes.data(), 1, ev.bytes.size(), out) == ev.bytes.size();
    if (fclose(out) != 0 || !ok) {
        fprintf(stderr, "write failed: %s\n", path.c_str());
        return false;
    }
    return true;
}

void strip_ogids(nlohmann::json& doc) {
    auto games = doc.find("games");
    if (games == doc.end() || !games->is_array()) return;
    for (auto& g : *games) {
        auto plies = g.find("plies");
        if (plies == g.end() || !plies->is_array()) continue;
        for (auto& p : *plies) {
            p.erase("ogid_before");
            p.erase("ogid_after");
        }
    }
}

bool print_jsonl(const Options& o, const StreamReader::Event& ev) {
    File f = ev.file;
    if (o.no_analysis) {
        if (!f.mtch) return true;
        f.analyses.clear();
    }
    std::string text = to_json(f);
    if (!o.ogid) {
        nlohmann::json doc = nlohmann::json::parse(text);
        strip_ogids(doc);
        text = doc.dump();
    }
    fputs(text.c_str(), stdout);
    fputc('\n', stdout);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    if (!parse_args(argc, argv, &o)) {
        fputs(USAGE, stderr);
        return 2;
    }
    FILE* in = o.input == "-" ? stdin : fopen(o.input.c_str(), "rb");
    if (!in) {
        fprintf(stderr, "cannot open %s: %s\n", o.input.c_str(), strerror(errno));
        return 2;
    }

    uint64_t members = 0, bytes = 0;
    std::map<std::string, uint64_t> shapes;
    const bool clean = drive(in, o.resync, [&](const StreamReader::Event& ev) {
        ++members;
        bytes += ev.length;
        ++shapes[shape_name(ev.file)];
        if (o.command == "split") return split_member(o.dir, ev);
        if (o.command == "to-jsonl") return print_jsonl(o, ev);
        return true;
    });
    if (in != stdin) fclose(in);

    if (o.command == "count") {
        printf("members %" PRIu64 "\nbytes %" PRIu64 "\n", members, bytes);
        for (const char* s : {"match", "combined", "analysis"}) printf("%s %" PRIu64 "\n", s, shapes[s]);
    } else if (o.command == "verify") {
        printf("%s: %" PRIu64 " valid members\n", clean ? "ok" : "FAILED", members);
    }
    return clean ? 0 : 1;
}
