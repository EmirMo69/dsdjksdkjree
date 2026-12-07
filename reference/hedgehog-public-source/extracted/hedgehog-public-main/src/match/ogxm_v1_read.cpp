// The frozen OGXM v1.6 reader.
//
// It is the front half of every migrated row and every v1 upload
// (docs/plans/OGXM_V2.md phase 4): v1 bytes reach v2 through this reader, the
// JSON projection and the v2 writer. So it changes only to fix a defect in
// reading what v1 files hold, never to follow the v1 writer in ogxm_io.cpp,
// which is deleted when v2 writing is switched on. The fuzzer points at it
// (plan 7.9): its input is untrusted.

#include "ogxm_io.hpp"
#include "ogxm_format.hpp"
#include "../cube/cube_types.h"  /* cube_limit_encode/decode */
#include "../lib/checksum.hpp"
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace ogxm {

using namespace format;

struct BufReader {
    const uint8_t* data;
    size_t size;
    size_t pos;

    bool read(void* dst, size_t len) {
        if (len > size - pos) return false;
        memcpy(dst, data + pos, len);
        pos += len;
        return true;
    }

    bool skip(size_t len) {
        if (len > size - pos) return false;
        pos += len;
        return true;
    }

    const uint8_t* peek(size_t len) const {
        if (len > size - pos) return nullptr;
        return data + pos;
    }

    size_t remaining() const { return size - pos; }
};

static int decode_ply(const uint8_t* data, size_t avail, OgxmPly* ply) {
    if (avail < 1) return 0;

    uint8_t first = data[0];
    ply->action_id = first & 0x1F;
    ply->color = (first >> 5) & 0x01;
    ply->num_moves = 0;
    memset(ply->moves, 0, sizeof(ply->moves));
    memset(ply->set_board, 0, sizeof(ply->set_board));
    ply->set_d1 = 0;
    ply->set_d2 = 0;

    if (ply->action_id > ACTION_SET_POSITION) return 0;

    if (ply->action_id == ACTION_SET_POSITION) {
        // A v1.2 illegal-play correction carries a packed dice byte before the
        // board (flagged in the first byte); a plain v1.1 edit does not.
        if (first & SET_POSITION_DICE_FLAG) {
            if (avail < 28) return 0;
            ply->set_d1 = data[1] & 0x0F;
            ply->set_d2 = (data[1] >> 4) & 0x0F;
            memcpy(ply->set_board, data + 2, 26);
            return 28;
        }
        if (avail < 27) return 0;
        memcpy(ply->set_board, data + 1, 26);
        return 27;
    }

    if (!is_dice_action(ply->action_id))
        return 1;

    uint8_t n_moves = move_bytes_for_action(ply->action_id);
    if (avail < static_cast<size_t>(1 + n_moves)) return 0;

    for (int i = 0; i < n_moves; i++) {
        uint8_t mb = data[1 + i];
        uint8_t start = mb & 0x1F;
        uint8_t pips = (mb >> 5) & 0x07;
        if (pips > 0) {
            ply->moves[ply->num_moves][0] = start;
            ply->moves[ply->num_moves][1] = pips;
            ply->num_moves++;
        }
    }

    return 1 + n_moves;
}

static IOResult read_mhdr(BufReader& r, uint32_t chunk_len, OgxmMatch* match) {
    size_t start = r.pos;
    if (chunk_len < sizeof(MhdrFixed)) return IOResult::CORRUPT_DATA;

    MhdrFixed hdr;
    if (!r.read(&hdr, sizeof(hdr))) return IOResult::READ_ERROR;

    match->match_length = hdr.match_length;
    match->flags = hdr.flags;
    match->result = hdr.result;
    match->source = hdr.source;
    match->white_score_final = hdr.white_score_final;
    match->black_score_final = hdr.black_score_final;
    match->white_score_start = hdr.white_score_start;
    match->black_score_start = hdr.black_score_start;
    /* Validated on the way in, so an unknown code reads as "nothing recorded"
     * and resolves to the standard 64 rather than half-honouring a rule nobody
     * can mean. */
    match->cube_limit = (uint8_t)cube_limit_decode(hdr.cube_limit);
    match->timestamp = hdr.timestamp;

    auto read_string = [&](std::string& s) -> bool {
        uint8_t len;
        if (!r.read(&len, 1)) return false;
        if (len > MAX_PLAYER_NAME) return false;
        s.resize(len);
        if (len > 0 && !r.read(s.data(), len)) return false;
        return true;
    };

    if (!read_string(match->player_white)) return IOResult::CORRUPT_DATA;
    if (!read_string(match->player_black)) return IOResult::CORRUPT_DATA;

    size_t consumed = r.pos - start;
    if (consumed < chunk_len) r.skip(chunk_len - consumed);

    return IOResult::SUCCESS;
}

static IOResult read_game(BufReader& r, uint32_t chunk_len, OgxmGame* game) {
    size_t start = r.pos;
    if (chunk_len < sizeof(GameHeader)) return IOResult::CORRUPT_DATA;

    GameHeader hdr;
    if (!r.read(&hdr, sizeof(hdr))) return IOResult::READ_ERROR;

    game->game_index = hdr.game_index;
    game->winner = hdr.winner;
    game->points_won = hdr.points_won;
    game->flags = hdr.flags;
    game->first_to_move = hdr.first_to_move;

    if (hdr.num_plies > MAX_PLIES_PER_GAME) return IOResult::LIMIT_EXCEEDED;

    const uint8_t* peek = r.peek(1);
    if (!peek) return IOResult::READ_ERROR;

    if (*peek == DEFAULT_BOARD_SENTINEL) {
        uint8_t sentinel[2];
        if (!r.read(sentinel, 2)) return IOResult::READ_ERROR;
        game->is_default_board = true;
        memset(game->initial_board, 0, sizeof(game->initial_board));
    } else {
        game->is_default_board = false;
        if (!r.read(game->initial_board, 26)) return IOResult::READ_ERROR;
        uint8_t pad;
        if (!r.read(&pad, 1)) return IOResult::READ_ERROR;
    }

    game->plies.resize(hdr.num_plies);
    for (int i = 0; i < hdr.num_plies; i++) {
        int consumed = decode_ply(r.data + r.pos, r.remaining(), &game->plies[i]);
        if (consumed == 0) return IOResult::CORRUPT_DATA;
        r.pos += consumed;
    }

    size_t total_consumed = r.pos - start;
    if (total_consumed < chunk_len) r.skip(chunk_len - total_consumed);

    return IOResult::SUCCESS;
}

static IOResult read_anal(BufReader& r, uint32_t chunk_len, OgxmAnalysis* anal,
                           uint16_t* out_num_checker, uint16_t* out_num_cube) {
    size_t start = r.pos;
    if (chunk_len < sizeof(AnalFixed)) return IOResult::CORRUPT_DATA;

    AnalFixed hdr;
    if (!r.read(&hdr, sizeof(hdr))) return IOResult::READ_ERROR;

    anal->ply = hdr.ply;
    // Zero on every file written before v1.6, which is exactly what those files
    // meant: cubeless, with no recorded x.
    anal->currency = hdr.currency;
    anal->cube_efficiency = hdr.cube_efficiency;
    anal->timestamp = hdr.timestamp;
    anal->duration_ms = hdr.duration_ms;

    *out_num_checker = hdr.num_checker_evals;
    *out_num_cube = hdr.num_cube_evals;

    uint8_t len;
    if (!r.read(&len, 1)) return IOResult::READ_ERROR;
    anal->model_id.resize(len);
    if (len > 0 && !r.read(anal->model_id.data(), len)) return IOResult::READ_ERROR;

    size_t consumed = r.pos - start;
    if (consumed < chunk_len) r.skip(chunk_len - consumed);

    return IOResult::SUCCESS;
}

static IOResult read_eval(BufReader& r, uint32_t chunk_len, OgxmAnalysis* anal,
                           uint16_t num_entries) {
    if (chunk_len < num_entries * sizeof(EvalEntry)) return IOResult::CORRUPT_DATA;

    for (uint16_t i = 0; i < num_entries; i++) {
        EvalEntry entry;
        if (!r.read(&entry, sizeof(entry))) return IOResult::READ_ERROR;

        if (entry.num_alts > MAX_ALTS_PER_DECISION) return IOResult::LIMIT_EXCEEDED;

        OgxmCheckerEval eval;
        eval.game_index = entry.game_index;
        eval.ply_index = entry.ply_index;
        eval.probs[0] = entry.win;
        eval.probs[1] = entry.gammon_win;
        eval.probs[2] = entry.bg_win;
        eval.probs[3] = entry.gammon_loss;
        eval.probs[4] = entry.bg_loss;
        eval.best_equity = entry.best_equity;
        eval.equity_loss = entry.equity_loss;
        eval.has_missed_double = (entry.flags & 0x01) != 0;
        eval.shortlisted = (entry.flags & 0x02) != 0;
        eval.expected_alts = entry.num_alts;
        eval.ply = entry.ply;

        anal->checker_evals.push_back(std::move(eval));
    }

    size_t consumed = num_entries * sizeof(EvalEntry);
    if (consumed < chunk_len) r.skip(chunk_len - consumed);

    return IOResult::SUCCESS;
}

static IOResult read_alts(BufReader& r, uint32_t chunk_len, OgxmAnalysis* anal) {
    // ALTS is a fixed-size array: each checker eval owns its declared count of
    // 17-byte AltEntry records (expected_alts, bounded by MAX_ALTS_PER_DECISION
    // on the EVAL read). The chunk length MUST equal the total exactly. A
    // mismatch means the section is incompatible with this reader -- most often
    // an older file whose ALTS held variable-length notation entries, or a
    // truncated chunk. The caller treats this as an "illegal ALTS" and drops the
    // (ancillary) analysis rather than failing the whole load, so old files still
    // open with their match intact. Nothing is appended before this returns.
    size_t total = 0;
    for (const auto& eval : anal->checker_evals) total += eval.expected_alts;
    if (chunk_len != total * sizeof(AltEntry)) return IOResult::CORRUPT_DATA;

    for (auto& eval : anal->checker_evals) {
        uint8_t n_alts = eval.expected_alts;
        for (uint8_t i = 0; i < n_alts; i++) {
            AltEntry e;
            if (!r.read(&e, sizeof(e))) return IOResult::READ_ERROR;

            OgxmAlt alt;
            alt.equity = e.equity;
            memcpy(alt.probs, e.probs, sizeof(alt.probs));
            alt.is_played = (e.flags & ALT_FLAG_IS_PLAYED) != 0;
            alt.rolled_out = (e.flags & ALT_FLAG_ROLLED_OUT) != 0;
            alt.ply = alt_flags_ply(e.flags);
            alt.num_moves = 0;
            for (int j = 0; j < 4; j++) {
                uint8_t start, pips;
                unpack_move_step(e.move[j], &start, &pips);
                if (pips > 0) {
                    alt.moves[alt.num_moves][0] = start;
                    alt.moves[alt.num_moves][1] = pips;
                    alt.num_moves++;
                }
            }
            eval.alternatives.push_back(std::move(alt));
        }
    }

    return IOResult::SUCCESS;
}

static IOResult read_cube(BufReader& r, uint32_t chunk_len, OgxmAnalysis* anal,
                           uint16_t num_entries) {
    if (chunk_len < num_entries * sizeof(CubeEntry)) return IOResult::CORRUPT_DATA;

    for (uint16_t i = 0; i < num_entries; i++) {
        CubeEntry entry;
        if (!r.read(&entry, sizeof(entry))) return IOResult::READ_ERROR;

        OgxmCubeEval ce;
        ce.game_index = entry.game_index;
        ce.ply_index = entry.ply_index;
        ce.type = entry.type;
        ce.correct_action = entry.correct_action;
        ce.played_action = entry.played_action;
        ce.no_double_eq = entry.no_double_equity;
        ce.double_take_eq = entry.double_take_equity;
        ce.double_pass_eq = entry.double_pass_equity;
        ce.probs[0] = entry.win;
        ce.probs[1] = entry.gammon_win;
        ce.probs[2] = entry.bg_win;
        ce.probs[3] = entry.gammon_loss;
        ce.probs[4] = entry.bg_loss;
        ce.equity_loss = entry.equity_loss;
        ce.ply = entry.ply;
        ce.take_point = entry.take_point;
        ce.window_flags = entry.window_flags;

        anal->cube_evals.push_back(std::move(ce));
    }

    size_t consumed = num_entries * sizeof(CubeEntry);
    if (consumed < chunk_len) r.skip(chunk_len - consumed);

    return IOResult::SUCCESS;
}

static IOResult read_sign(BufReader& r, uint32_t chunk_len, OgxmAnalysis* anal) {
    if (chunk_len < sizeof(SignFixed)) return IOResult::CORRUPT_DATA;

    SignFixed hdr;
    if (!r.read(&hdr, sizeof(hdr))) return IOResult::READ_ERROR;

    // The three variable-length fields must fit within the declared chunk; a
    // hostile file could otherwise claim lengths that read into the next chunk.
    size_t need = sizeof(SignFixed) + static_cast<size_t>(hdr.key_id_len) +
                  hdr.public_key_len + hdr.signature_len;
    if (chunk_len < need) return IOResult::CORRUPT_DATA;

    OgxmSignature sig;
    sig.algorithm = hdr.algorithm;
    sig.key_id.resize(hdr.key_id_len);
    if (hdr.key_id_len && !r.read(sig.key_id.data(), hdr.key_id_len)) return IOResult::READ_ERROR;
    sig.public_key.resize(hdr.public_key_len);
    if (hdr.public_key_len && !r.read(sig.public_key.data(), hdr.public_key_len)) return IOResult::READ_ERROR;
    sig.signature.resize(hdr.signature_len);
    if (hdr.signature_len && !r.read(sig.signature.data(), hdr.signature_len)) return IOResult::READ_ERROR;

    anal->signature = std::move(sig);
    return IOResult::SUCCESS;
}

static IOResult read_clck(BufReader& r, uint32_t chunk_len, OgxmClock* clock) {
    size_t start = r.pos;
    if (chunk_len < sizeof(ClockHeader) + sizeof(TimestampSeriesHeader))
        return IOResult::CORRUPT_DATA;

    ClockHeader hdr;
    if (!r.read(&hdr, sizeof(hdr))) return IOResult::READ_ERROR;

    clock->reserve_ms = hdr.reserve_ms;
    clock->delay_ms = hdr.delay_ms;
    clock->increment_ms = hdr.increment_ms;
    clock->start_timestamp = hdr.start_timestamp;
    clock->flags = hdr.flags;

    TimestampSeriesHeader ts_hdr;
    if (!r.read(&ts_hdr, sizeof(ts_hdr))) return IOResult::READ_ERROR;

    if (ts_hdr.length == 0 || ts_hdr.precision == 0) {
        size_t consumed = r.pos - start;
        if (consumed < chunk_len) r.skip(chunk_len - consumed);
        return IOResult::SUCCESS;
    }

    if (ts_hdr.length > MAX_TOTAL_PLIES) return IOResult::LIMIT_EXCEEDED;
    /*
     * small_bits is the LSB field width; the MSB unary count is shifted left by
     * small_bits into a 32-bit delta below. Restrict to 1..31: 0 makes
     * fields_per_word divide by zero, and 32 would make the `<< small_bits`
     * shift hit a width-of-type shift (UB on uint32_t). Encoder-unreachable in
     * practice (write_clck only emits widths it computes), but a hostile file
     * can claim any value, so reject out-of-range as corrupt. (T23, OGXM L5)
     */
    if (ts_hdr.small_bits == 0 || ts_hdr.small_bits > 31) return IOResult::CORRUPT_DATA;

    uint8_t small_bits = ts_hdr.small_bits;
    uint32_t fields_per_word = 64 / small_bits;
    uint32_t num_lsb_words = (ts_hdr.length + fields_per_word - 1) / fields_per_word;

    // Validate LSB blob fits in remaining chunk
    size_t consumed_so_far = r.pos - start;
    size_t remaining_chunk = (consumed_so_far < chunk_len) ? (chunk_len - consumed_so_far) : 0;
    if (num_lsb_words * 8 > remaining_chunk) return IOResult::CORRUPT_DATA;

    std::vector<uint64_t> lsb_words(num_lsb_words);
    if (num_lsb_words > 0) {
        if (!r.read(lsb_words.data(), num_lsb_words * 8)) return IOResult::READ_ERROR;
    }

    // MSB blob is remaining bytes
    consumed_so_far = r.pos - start;
    size_t msb_bytes = (consumed_so_far < chunk_len) ? (chunk_len - consumed_so_far) : 0;
    std::vector<uint8_t> msb_data(msb_bytes);
    if (msb_bytes > 0) {
        if (!r.read(msb_data.data(), msb_bytes)) return IOResult::READ_ERROR;
    }

    // Decode MSB unary
    std::vector<uint32_t> msb_values(ts_hdr.length);
    {
        size_t bit_pos = 0;
        size_t total_bits = msb_data.size() * 8;
        for (uint32_t i = 0; i < ts_hdr.length; i++) {
            uint32_t count = 0;
            while (bit_pos < total_bits) {
                size_t byte_idx = bit_pos / 8;
                uint8_t bit_idx = bit_pos % 8;
                bool bit = (msb_data[byte_idx] >> bit_idx) & 1;
                bit_pos++;
                if (!bit) break;
                count++;
            }
            msb_values[i] = count;
        }
    }

    // Reconstruct absolute timestamps
    uint64_t lsb_mask = (1ULL << small_bits) - 1;
    clock->timestamps.resize(ts_hdr.length + 1);
    clock->timestamps[0] = 0;

    for (uint32_t i = 0; i < ts_hdr.length; i++) {
        uint32_t word_idx = i / fields_per_word;
        uint32_t field_idx = i % fields_per_word;
        uint32_t lsb = 0;
        if (word_idx < lsb_words.size()) {
            uint32_t shift = field_idx * small_bits;
            if (shift < 64)
                lsb = static_cast<uint32_t>((lsb_words[word_idx] >> shift) & lsb_mask);
        }
        // 64-bit shift/or so no width can reach uint32_t shift UB (T23, OGXM L5).
        uint64_t delta_q = (static_cast<uint64_t>(msb_values[i]) << small_bits) | lsb;
        uint64_t delta_ms = delta_q * ts_hdr.precision;
        clock->timestamps[i + 1] = clock->timestamps[i] + delta_ms;
    }

    return IOResult::SUCCESS;
}

// Read VIDO into `video`. Returns false when the chunk is unusable, which the
// caller turns into "drop the chunk, keep the match": video marks are a
// convenience, and a match must never fail to load over them.
static bool read_vido(BufReader& r, uint32_t chunk_len, const OgxmMatch* match,
                      OgxmVideo* video) {
    if (chunk_len < sizeof(VidoHeader)) return false;

    VidoHeader hdr;
    if (!r.read(&hdr, sizeof(hdr))) return false;
    if (hdr.version != VIDO_VERSION) return false;
    if (hdr.url_len > MAX_VIDEO_URL) return false;
    if (hdr.mark_count > MAX_TOTAL_PLIES) return false;

    // Exact size: header + url + fixed-size marks. Anything else means the
    // writer and the reader disagree about the layout.
    uint64_t expected = static_cast<uint64_t>(sizeof(VidoHeader)) + hdr.url_len +
                        static_cast<uint64_t>(hdr.mark_count) * sizeof(VideoMarkEntry);
    if (expected != chunk_len) return false;

    std::string url(hdr.url_len, '\0');
    if (hdr.url_len > 0 && !r.read(url.data(), hdr.url_len)) return false;
    // A URL we would not store is dropped on its own, not taken as evidence the
    // chunk is corrupt: the marks are still good, and a transcript that has lost
    // only the link to its recording is worth more than one that lost both.
    if (!video_url_is_storable(url, hdr.kind)) url.clear();

    video->url = std::move(url);
    video->kind = hdr.kind;
    video->is_live = (hdr.flags & VIDEO_FLAG_WAS_LIVE) != 0;
    video->offset_ms = hdr.offset_ms;
    video->marks.clear();
    video->marks.reserve(hdr.mark_count);

    for (uint32_t i = 0; i < hdr.mark_count; i++) {
        VideoMarkEntry e;
        if (!r.read(&e, sizeof(e))) return false;

        // Silently drop a mark that addresses a ply this match does not have.
        // Re-transcribing or correcting a position renumbers plies, and a stale
        // mark is worth less than the load it would otherwise fail.
        if (e.game_index >= match->games.size()) continue;
        if (e.ply_index >= match->games[e.game_index].plies.size()) continue;

        OgxmVideoMark m;
        m.game_index = e.game_index;
        m.ply_index = e.ply_index;
        m.video_ms = e.video_ms;
        m.wall_ms = (hdr.base_wall_ms != 0 && e.wall_delta_ms != VIDEO_WALL_DELTA_UNKNOWN)
                    ? hdr.base_wall_ms + e.wall_delta_ms : 0;
        m.behind_live_ms = (e.behind_live_s == VIDEO_BEHIND_LIVE_ABSENT)
                           ? -1 : static_cast<int32_t>(e.behind_live_s) * 1000;
        m.hand_anchored = (e.flags & VIDEO_MARK_FLAG_HAND_ANCHORED) != 0;
        video->marks.push_back(m);
    }

    return true;
}

IOResult load(OgxmMatch* match, const uint8_t* data, size_t size) {
    if (size < sizeof(FileHeader) + sizeof(EndMarker)) return IOResult::CORRUPT_DATA;
    if (size > MAX_FILE_SIZE) return IOResult::FILE_TOO_LARGE;

    BufReader r = {data, size, 0};

    FileHeader file_hdr;
    if (!r.read(&file_hdr, sizeof(file_hdr))) return IOResult::READ_ERROR;
    if (file_hdr.magic != OGXM_MAGIC) return IOResult::INVALID_MAGIC;
    if (file_hdr.min_reader_major > VERSION_MAJOR) return IOResult::VERSION_MISMATCH;
    if (file_hdr.min_reader_major == VERSION_MAJOR &&
        file_hdr.min_reader_minor > VERSION_MINOR) return IOResult::VERSION_MISMATCH;
    if (file_hdr.file_size != size) return IOResult::SIZE_MISMATCH;

    bool has_mhdr = false;
    bool saw_end = false;
    size_t chunk_count = 0;
    size_t csum_chunk_pos = 0;
    bool has_csum = false;
    bool past_csum = false;
    // Stored checksum value + the algorithm the writer recorded in the CSUM
    // header. The verify path below honors this algorithm (CRC32 or SHA-256)
    // instead of always recomputing CRC32 (OGXM L3). 32 bytes covers SHA-256.
    uint8_t stored_checksum[32] = {0};
    size_t stored_checksum_len = 0;
    ogx::ChecksumAlgo csum_algo = ogx::ChecksumAlgo::CRC32;
    OgxmAnalysis* current_anal = nullptr;
    // Set once an illegal/incompatible ALTS section is seen: all analysis blocks
    // are then wiped and any further ANAL/EVAL/ALTS/CUBE/SIGN chunks are ignored,
    // so an old file (with the pre-fixed-size ALTS layout) loads with no analysis
    // but its match fully intact.
    bool drop_all_analysis = false;
    uint16_t expected_checker_evals = 0;
    uint16_t expected_cube_evals = 0;

    while (r.remaining() >= sizeof(EndMarker)) {
        if (chunk_count >= MAX_CHUNKS) return IOResult::LIMIT_EXCEEDED;

        if (r.remaining() == sizeof(EndMarker)) {
            EndMarker end;
            if (!r.read(&end, sizeof(end))) return IOResult::READ_ERROR;
            if (end.magic != END_MAGIC) return IOResult::CORRUPT_DATA;
            if (end.file_size != file_hdr.file_size) return IOResult::SIZE_MISMATCH;
            saw_end = true;
            break;
        }

        size_t chunk_start_pos = r.pos;
        ChunkHeader chunk_hdr;
        if (!r.read(&chunk_hdr, sizeof(chunk_hdr))) return IOResult::READ_ERROR;
        if (chunk_hdr.length > MAX_CHUNK_SIZE) return IOResult::LIMIT_EXCEEDED;
        if (chunk_hdr.length > r.remaining()) return IOResult::CORRUPT_DATA;

        // Reject data chunks after CSUM (not covered by checksum)
        if (past_csum && chunk_hdr.type != CHUNK_CSUM) return IOResult::CORRUPT_DATA;

        chunk_count++;

        // Structural ordering (OGXM R2): the first chunk must be MHDR, and MHDR
        // appears at most once. A misordered or duplicated structural chunk is
        // treated as corruption rather than last-wins. ANAL may now repeat (one
        // per analysis block), bounded by MAX_ANALYSES so a hostile file cannot
        // allocate an unbounded number of analyses.
        if (chunk_count == 1 && chunk_hdr.type != CHUNK_MHDR) return IOResult::CORRUPT_DATA;
        if (chunk_hdr.type == CHUNK_MHDR && has_mhdr) return IOResult::CORRUPT_DATA;
        if (chunk_hdr.type == CHUNK_ANAL && match->analyses.size() >= MAX_ANALYSES)
            return IOResult::LIMIT_EXCEEDED;

        // Bound every sub-reader to its own chunk: a length-prefixed field can
        // no longer read past chunk_hdr.length into the following chunk's bytes
        // (OGXM L4). The main reader advances by exactly the chunk length below,
        // independent of how much the sub-reader consumed.
        size_t chunk_end = r.pos + chunk_hdr.length;
        BufReader sub = { r.data, chunk_end, r.pos };

        if (chunk_hdr.type == CHUNK_MHDR) {
            IOResult res = read_mhdr(sub, chunk_hdr.length, match);
            if (res != IOResult::SUCCESS) return res;
            has_mhdr = true;

        } else if (chunk_hdr.type == CHUNK_GAME) {
            if (match->games.size() >= MAX_GAMES) return IOResult::LIMIT_EXCEEDED;
            OgxmGame game;
            IOResult res = read_game(sub, chunk_hdr.length, &game);
            if (res != IOResult::SUCCESS) return res;
            match->games.push_back(std::move(game));

        } else if (chunk_hdr.type == CHUNK_ANAL) {
            // Start a new analysis block. Subsequent EVAL/ALTS/CUBE/SIGN chunks
            // bind to it via current_anal until the next ANAL. emplace_back may
            // reallocate the vector, so current_anal is re-pointed here (and only
            // here); the ancillary chunks that follow grow their own inner
            // vectors, never match->analyses, so the pointer stays valid.
            // Once an illegal ALTS has wiped analysis for this file, ignore any
            // further blocks entirely.
            if (!drop_all_analysis) {
                match->analyses.emplace_back();
                current_anal = &match->analyses.back();
                IOResult res = read_anal(sub, chunk_hdr.length, current_anal,
                                          &expected_checker_evals, &expected_cube_evals);
                if (res != IOResult::SUCCESS) return res;
            }

        } else if (chunk_hdr.type == CHUNK_EVAL) {
            if (current_anal) {
                IOResult res = read_eval(sub, chunk_hdr.length, current_anal,
                                          expected_checker_evals);
                if (res != IOResult::SUCCESS) return res;
            }

        } else if (chunk_hdr.type == CHUNK_ALTS) {
            if (current_anal) {
                IOResult res = read_alts(sub, chunk_hdr.length, current_anal);
                if (res != IOResult::SUCCESS) {
                    // Illegal / incompatible ALTS section (e.g. a pre-fixed-size
                    // file's variable-length notation entries, or a truncated
                    // chunk). Analysis is ancillary: wipe ALL analysis blocks and
                    // ignore any further analysis chunks, keeping the match rather
                    // than failing the load. This makes old files open cleanly
                    // (with no analysis) instead of erroring out.
                    match->analyses.clear();
                    current_anal = nullptr;
                    drop_all_analysis = true;
                    expected_checker_evals = 0;
                    expected_cube_evals = 0;
                }
            }

        } else if (chunk_hdr.type == CHUNK_CUBE) {
            if (current_anal) {
                IOResult res = read_cube(sub, chunk_hdr.length, current_anal,
                                          expected_cube_evals);
                if (res != IOResult::SUCCESS) return res;
            }

        } else if (chunk_hdr.type == CHUNK_CLCK) {
            match->clock.emplace();
            IOResult res = read_clck(sub, chunk_hdr.length, &match->clock.value());
            if (res != IOResult::SUCCESS) return res;

        } else if (chunk_hdr.type == CHUNK_VIDO) {
            // Marks address plies, so this chunk is written (and read) after the
            // GAME chunks it points into. A chunk that does not parse, or whose
            // URL is not plain text, is dropped whole and the match loads
            // without it.
            OgxmVideo video;
            if (read_vido(sub, chunk_hdr.length, match, &video) && video.has_value())
                match->video = std::move(video);

        } else if (chunk_hdr.type == CHUNK_SIGN) {
            // Binds to the current analysis block, like EVAL/ALTS/CUBE. A SIGN
            // with no preceding ANAL is ignored (nothing to attach it to).
            if (current_anal) {
                IOResult res = read_sign(sub, chunk_hdr.length, current_anal);
                if (res != IOResult::SUCCESS) return res;
            }

        } else if (chunk_hdr.type == CHUNK_CSUM) {
            csum_chunk_pos = chunk_start_pos;
            has_csum = true;
            past_csum = true;
            // Honor csum_hdr.algorithm rather than assuming CRC32 (OGXM L3).
            // Mirrors the OGXF loader (nn_io.cpp): dispatch on the recorded
            // algorithm, read exactly checksum_size() bytes, and reject an
            // unknown algorithm as corrupt rather than silently passing.
            if (chunk_hdr.length >= sizeof(CsumChunkHeader)) {
                CsumChunkHeader csum_hdr;
                if (!sub.read(&csum_hdr, sizeof(csum_hdr))) return IOResult::READ_ERROR;
                csum_algo = static_cast<ogx::ChecksumAlgo>(csum_hdr.algorithm);
                stored_checksum_len = ogx::checksum_size(csum_algo);
                if (stored_checksum_len == 0 || stored_checksum_len > sizeof(stored_checksum)) {
                    // Unknown/unsupported algorithm: do not load unverified data.
                    return IOResult::CORRUPT_DATA;
                }
                if (!sub.read(stored_checksum, stored_checksum_len))
                    return IOResult::READ_ERROR;
            }

        } else {
            if (chunk_hdr.flags & CHUNK_FLAG_CRITICAL) return IOResult::INVALID_CHUNK;
        }

        // Forward-compatible advance: skip any trailing bytes a newer writer may
        // have appended to this chunk (the bounded sub-reader could not read
        // them) and land exactly on the next chunk header.
        r.pos = chunk_end;
    }

    // The file must terminate with a valid END marker reached at remaining()==0,
    // not merely run out of whole chunks (OGXM R1). Trailing bytes that are too
    // short to form a chunk header would otherwise pass silently.
    if (!saw_end) return IOResult::CORRUPT_DATA;
    if (!has_mhdr) return IOResult::MISSING_CHUNK;
    if (!has_csum) return IOResult::MISSING_CHUNK;

    // Verify checksum using the algorithm the writer recorded (OGXM L3). The
    // bytes covered are [0, csum_chunk_pos) - everything before the CSUM chunk -
    // matching what save() checksums.
    if (stored_checksum_len == 0) return IOResult::CORRUPT_DATA;
    ogx::ChecksumContext ctx;
    ogx::checksum_init(&ctx, csum_algo);
    ogx::checksum_update(&ctx, data, csum_chunk_pos);
    uint8_t computed[32];
    size_t computed_len = 0;
    ogx::checksum_final(&ctx, computed, &computed_len);

    if (computed_len != stored_checksum_len) return IOResult::CHECKSUM_MISMATCH;
    if (memcmp(computed, stored_checksum, stored_checksum_len) != 0)
        return IOResult::CHECKSUM_MISMATCH;

    return IOResult::SUCCESS;
}

IOResult load_file(OgxmMatch* match, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return IOResult::FILE_NOT_FOUND;

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (file_size <= 0 || static_cast<size_t>(file_size) > MAX_FILE_SIZE) {
        fclose(f);
        return IOResult::FILE_TOO_LARGE;
    }

    std::vector<uint8_t> data(file_size);
    if (fread(data.data(), 1, file_size, f) != static_cast<size_t>(file_size)) {
        fclose(f);
        return IOResult::READ_ERROR;
    }
    fclose(f);

    return load(match, data.data(), data.size());
}

}  // namespace ogxm
