// ogxm_roundtrip - minimal OGXM read/write demo.
//
// Two modes:
//   ./build/ogxm_roundtrip                 build a short match in memory and
//                                          round-trip it: model -> v2 binary ->
//                                          JSON -> model -> v2 binary, checking
//                                          the two binaries match byte for byte.
//   ./build/ogxm_roundtrip match.ogxm      load a real .ogxm file (v2, or v1
//                                          through the frozen v1 reader) and
//                                          print its JSON, positions replayed.
//
// ogxm::v2::save/load are the binary codec (docs/OGXM_FORMAT_SPEC.md);
// ogxm::bytes_to_json / ogxm::v2::from_json are the JSON projection
// (docs/OGXM_JSON_SPEC.md). The same code is compiled into libogxm.so (Python
// ctypes) and ogxm.wasm (browser/JS).

#include "match/ogxm2_io.hpp"
#include "match/ogxm2_json.hpp"
#include "match/ogxm_json.hpp"
#include "match/ogxm_schema.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace ogxm::v2;
namespace schema = ogxm::schema;

static int fail(const char* what, Error e) {
    std::fprintf(stderr, "%s: %s\n", what, error_name(e));
    return 1;
}

static bool read_file(const char* path, std::vector<uint8_t>* out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n < 0) { std::fclose(f); return false; }
    out->resize(static_cast<size_t>(n));
    size_t got = std::fread(out->data(), 1, out->size(), f);
    std::fclose(f);
    return got == out->size();
}

static int dump_file(const char* path) {
    std::vector<uint8_t> bytes;
    if (!read_file(path, &bytes)) {
        std::fprintf(stderr, "cannot read %s\n", path);
        return 1;
    }
    std::string json;
    ogxm::IOResult r = ogxm::bytes_to_json(bytes.data(), bytes.size(), &json);
    if (r != ogxm::IOResult::SUCCESS) {
        std::fprintf(stderr, "load: %s\n", ogxm::ogxm_error_string(r));
        return 1;
    }
    std::printf("%s\n", json.c_str());
    return 0;
}

// A dice ply: the seat that rolled, the roll's action id (spec 9.14) and the
// checker steps as (from point, pips).
static PlyRecord roll(uint8_t seat, uint32_t action, Steps steps) {
    PlyRecord p;
    p.head.seat = seat;
    p.head.action = action;
    p.head.steps = std::move(steps);
    return p;
}

static int roundtrip_demo() {
    const uint8_t WHITE = 0, BLACK = 1;

    // 1. A 7-point match with one game: White opens 31, Black replies 66,
    //    White plays 21. Every play is legal; the writer replays and refuses
    //    one that is not.
    File match;
    match.mtch.emplace();
    match.mtch->match_length = 7;
    match.mtch->variant = schema::Variant_backgammon;
    match.mtch->white_name = std::string("Alice");
    match.mtch->black_name = std::string("Bob");
    match.mtch->rules = 1u << schema::Rules_crawford;

    GameSection game;
    game.plies.push_back(roll(WHITE, 2, {{17, 3}, {19, 1}}));
    game.plies.push_back(roll(BLACK, 20, {{24, 6}, {24, 6}, {13, 6}, {13, 6}}));
    game.plies.push_back(roll(WHITE, 1, {{1, 2}, {3, 1}}));
    match.games.push_back(std::move(game));

    // 2. model -> binary
    Bytes bin1;
    Error e = save(match, &bin1);
    if (e != Error::OK) return fail("save", e);
    std::printf("serialized %zu bytes (magic %c%c%c%c)\n",
                bin1.size(), bin1[0], bin1[1], bin1[2], bin1[3]);

    // 3. binary -> JSON, the interchange shape shared with JS and Python
    std::string json;
    ogxm::IOResult r = ogxm::bytes_to_json(bin1.data(), bin1.size(), &json);
    if (r != ogxm::IOResult::SUCCESS) {
        std::fprintf(stderr, "bytes_to_json: %s\n", ogxm::ogxm_error_string(r));
        return 1;
    }
    std::printf("--- JSON ---\n%s\n", json.c_str());

    // 4. JSON -> model -> binary, which must reproduce step 2 exactly.
    File back;
    e = from_json(json.c_str(), json.size(), &back);
    if (e != Error::OK) return fail("from_json", e);
    Bytes bin2;
    e = save(back, &bin2);
    if (e != Error::OK) return fail("save(from_json)", e);

    bool identical = (bin1 == bin2);
    std::printf("--- round-trip %s (binary -> JSON -> binary is %sidentical) ---\n",
                identical ? "OK" : "MISMATCH", identical ? "" : "NOT ");
    return identical ? 0 : 2;
}

int main(int argc, char** argv) {
    if (argc >= 2) return dump_file(argv[1]);
    return roundtrip_demo();
}
