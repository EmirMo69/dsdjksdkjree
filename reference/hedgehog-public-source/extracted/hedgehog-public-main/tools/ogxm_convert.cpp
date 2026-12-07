/**
 * ogxm_convert - Convert between OGXM binary and JSON formats.
 *
 * Usage:
 *   ogxm_convert --to-binary < input.json > output.ogxm
 *   ogxm_convert --to-json   < input.ogxm > output.json
 *
 * Reads from stdin, writes to stdout.  The JSON path includes position
 * replay so ogid_before / ogid_after are always populated.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "src/match/ogxm_io.hpp"
#include "src/match/ogxm_json.hpp"

static std::vector<uint8_t> read_stdin_binary() {
    std::vector<uint8_t> buf;
    uint8_t chunk[8192];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), stdin)) > 0)
        buf.insert(buf.end(), chunk, chunk + n);
    return buf;
}

static std::string read_stdin_text() {
    std::string buf;
    char chunk[8192];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk), stdin)) > 0)
        buf.append(chunk, n);
    return buf;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: ogxm_convert --to-binary | --to-json\n");
        return 1;
    }

    bool to_binary = strcmp(argv[1], "--to-binary") == 0;
    bool to_json   = strcmp(argv[1], "--to-json") == 0;

    if (!to_binary && !to_json) {
        fprintf(stderr, "Usage: ogxm_convert --to-binary | --to-json\n");
        return 1;
    }

    if (to_binary) {
        /* JSON → binary OGXM */
        std::string json = read_stdin_text();
        if (json.empty()) {
            fprintf(stderr, "Error: empty input\n");
            return 1;
        }

        std::vector<uint8_t> data;
        ogxm::IOResult res = ogxm::json_to_bytes(json.c_str(), json.size(), &data);
        if (res != ogxm::IOResult::SUCCESS) {
            fprintf(stderr, "Error: %s (%d)\n", ogxm::ogxm_error_string(res), (int)res);
            return 1;
        }

        fwrite(data.data(), 1, data.size(), stdout);
        fflush(stdout);
    } else {
        /* Binary OGXM → JSON (includes position replay) */
        std::vector<uint8_t> data = read_stdin_binary();
        if (data.empty()) {
            fprintf(stderr, "Error: empty input\n");
            return 1;
        }

        /* either major version; positions replayed into ogid_before/ogid_after */
        std::string json;
        ogxm::IOResult res = ogxm::bytes_to_json(data.data(), data.size(), &json);
        if (res != ogxm::IOResult::SUCCESS) {
            fprintf(stderr, "Error: %s (%d)\n", ogxm::ogxm_error_string(res), (int)res);
            return 1;
        }
        fwrite(json.c_str(), 1, json.size(), stdout);
        fputc('\n', stdout);
        fflush(stdout);
    }

    return 0;
}
