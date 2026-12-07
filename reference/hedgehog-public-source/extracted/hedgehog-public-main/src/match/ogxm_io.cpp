#include "ogxm_io.hpp"
#include "ogxm_format.hpp"
#include "../cube/cube_types.h"  /* cube_limit_encode/decode */
#include "../lib/checksum.hpp"
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace ogxm {

using namespace format;

const char* ogxm_error_string(IOResult result) {
    switch (result) {
        case IOResult::SUCCESS:          return "Success";
        case IOResult::FILE_NOT_FOUND:   return "File not found";
        case IOResult::READ_ERROR:       return "Read error";
        case IOResult::INVALID_MAGIC:    return "Invalid magic number";
        case IOResult::VERSION_MISMATCH: return "Version mismatch";
        case IOResult::CHECKSUM_MISMATCH:return "Checksum mismatch";
        case IOResult::CORRUPT_DATA:     return "Corrupt data";
        case IOResult::WRITE_ERROR:      return "Write error";
        case IOResult::FILE_TOO_LARGE:   return "File too large";
        case IOResult::INVALID_CHUNK:    return "Invalid chunk";
        case IOResult::MISSING_CHUNK:    return "Missing required chunk";
        case IOResult::SIZE_MISMATCH:    return "Size mismatch";
        case IOResult::LIMIT_EXCEEDED:   return "Security limit exceeded";
        case IOResult::UNREPRESENTABLE:  return "Not representable in OGXM v1";
        default:                         return "Unknown error";
    }
}

// ============================================================================
// Ply encoding
// ============================================================================

static int encode_ply(const OgxmPly& ply, uint8_t* out) {
    uint8_t first_byte = (ply.action_id & 0x1F) | ((ply.color ? 1 : 0) << 5);

    if (ply.action_id == ACTION_SET_POSITION) {
        // First byte (action+color), optionally a packed dice byte for an
        // illegal play, then the 26-byte signed board payload. The dice byte is
        // present iff the first byte's SET_POSITION_DICE_FLAG is set, so the
        // payload is self-describing (27 bytes plain, 28 bytes with dice).
        bool has_dice = ply.set_d1 >= 1 && ply.set_d1 <= 6 &&
                        ply.set_d2 >= 1 && ply.set_d2 <= 6;
        if (has_dice) {
            out[0] = first_byte | SET_POSITION_DICE_FLAG;
            out[1] = (ply.set_d1 & 0x0F) | ((ply.set_d2 & 0x0F) << 4);
            memcpy(out + 2, ply.set_board, 26);
            return 28;
        }
        out[0] = first_byte;
        memcpy(out + 1, ply.set_board, 26);
        return 27;
    }

    if (!is_dice_action(ply.action_id)) {
        out[0] = first_byte;
        return 1;
    }

    uint8_t n_moves = move_bytes_for_action(ply.action_id);

    // Bits 6-7 of first byte hold low 2 bits of first move byte (redundant
    // with byte 1, but required by spec). Complete move bytes follow.
    uint8_t move0 = 0;
    if (ply.num_moves > 0)
        move0 = pack_move_step(ply.moves[0][0], ply.moves[0][1]);
    first_byte |= (move0 & 0x03) << 6;
    out[0] = first_byte;

    for (int i = 0; i < n_moves; i++) {
        uint8_t mb = 0;
        if (i < ply.num_moves)
            mb = pack_move_step(ply.moves[i][0], ply.moves[i][1]);
        out[1 + i] = mb;
    }

    return 1 + n_moves;
}

// ============================================================================
// MHDR write
// ============================================================================

static void write_mhdr(std::vector<uint8_t>& buf, const OgxmMatch* match) {
    uint32_t total = 0;
    for (const auto& g : match->games)
        total += static_cast<uint32_t>(g.plies.size());

    MhdrFixed hdr = {};
    hdr.match_length = match->match_length;
    hdr.num_games = static_cast<uint8_t>(match->games.size());
    hdr.flags = match->flags;
    hdr.white_score_final = match->white_score_final;
    hdr.black_score_final = match->black_score_final;
    hdr.white_score_start = match->white_score_start;
    hdr.black_score_start = match->black_score_start;
    hdr.cube_limit = cube_limit_encode(match->cube_limit);
    hdr.result = match->result;
    hdr.source = match->source;
    hdr.timestamp = match->timestamp;
    hdr.total_plies = (total > 0xFFFF) ? 0xFFFF : static_cast<uint16_t>(total);

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));

    auto write_string = [&](const std::string& s) {
        uint8_t len = static_cast<uint8_t>(std::min(s.size(), static_cast<size_t>(255)));
        buf.push_back(len);
        buf.insert(buf.end(), s.begin(), s.begin() + len);
    };
    write_string(match->player_white);
    write_string(match->player_black);
}

// ============================================================================
// GAME write
// ============================================================================

static void write_game(std::vector<uint8_t>& buf, const OgxmGame* game) {
    GameHeader hdr = {};
    hdr.game_index = game->game_index;
    hdr.num_plies = static_cast<uint16_t>(game->plies.size());
    hdr.winner = game->winner;
    hdr.points_won = game->points_won;
    hdr.flags = game->flags;
    hdr.first_to_move = game->first_to_move;

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));

    if (game->is_default_board) {
        buf.push_back(DEFAULT_BOARD_SENTINEL);
        buf.push_back(DEFAULT_BOARD_SENTINEL);
    } else {
        buf.insert(buf.end(), reinterpret_cast<const uint8_t*>(game->initial_board),
                   reinterpret_cast<const uint8_t*>(game->initial_board) + 26);
        buf.push_back(0x00);
    }

    uint8_t ply_buf[32];  // max 28 (ACTION_SET_POSITION w/ dice: 1 + 1 + 26-byte board)
    for (const auto& ply : game->plies) {
        int n = encode_ply(ply, ply_buf);
        buf.insert(buf.end(), ply_buf, ply_buf + n);
    }
}

// ============================================================================
// ANAL write
// ============================================================================

static void write_anal(std::vector<uint8_t>& buf, const OgxmAnalysis* anal) {
    AnalFixed hdr = {};
    hdr.ply = anal->ply;
    hdr.currency = anal->currency;
    hdr.cube_efficiency = anal->cube_efficiency;
    hdr.num_checker_evals = static_cast<uint16_t>(anal->checker_evals.size());
    hdr.num_cube_evals = static_cast<uint16_t>(anal->cube_evals.size());
    hdr.timestamp = anal->timestamp;
    hdr.duration_ms = anal->duration_ms;

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));

    uint8_t len = static_cast<uint8_t>(std::min(anal->model_id.size(), static_cast<size_t>(255)));
    buf.push_back(len);
    buf.insert(buf.end(), anal->model_id.begin(), anal->model_id.begin() + len);
}

// ============================================================================
// EVAL write
// ============================================================================

static void write_eval(std::vector<uint8_t>& buf, const OgxmAnalysis* anal) {
    for (const auto& eval : anal->checker_evals) {
        EvalEntry entry = {};
        entry.game_index = eval.game_index;
        entry.ply_index = eval.ply_index;
        entry.win = eval.probs[0];
        entry.gammon_win = eval.probs[1];
        entry.bg_win = eval.probs[2];
        entry.gammon_loss = eval.probs[3];
        entry.bg_loss = eval.probs[4];
        entry.best_equity = eval.best_equity;
        entry.equity_loss = eval.equity_loss;
        entry.num_alts = static_cast<uint8_t>(
            std::min(eval.alternatives.size(), static_cast<size_t>(MAX_ALTS_PER_DECISION)));
        entry.ply = eval.ply;
        entry.flags = (uint8_t)((eval.has_missed_double ? 0x01 : 0x00) |
                               (eval.shortlisted ? 0x02 : 0x00));

        buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&entry),
                   reinterpret_cast<uint8_t*>(&entry) + sizeof(entry));
    }
}

// ============================================================================
// ALTS write
// ============================================================================

static void write_alts(std::vector<uint8_t>& buf, const OgxmAnalysis* anal) {
    for (const auto& eval : anal->checker_evals) {
        // Cap at MAX_ALTS_PER_DECISION so we write exactly as many records as the
        // EVAL chunk's num_alts declares (write_eval applies the same cap). Their
        // counts MUST agree or read_alts's per-eval partition desyncs.
        size_t written = 0;
        for (const auto& alt : eval.alternatives) {
            if (written >= MAX_ALTS_PER_DECISION) break;
            AltEntry e = {};
            for (int j = 0; j < 4; j++) {
                e.move[j] = (j < alt.num_moves)
                    ? pack_move_step(alt.moves[j][0], alt.moves[j][1]) : 0;
            }
            e.equity = alt.equity;
            memcpy(e.probs, alt.probs, sizeof(e.probs));
            e.flags = (uint8_t)((alt.is_played ? ALT_FLAG_IS_PLAYED : 0) |
                                (alt.rolled_out ? ALT_FLAG_ROLLED_OUT : 0) |
                                alt_flags_encode_ply(alt.ply));
            buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&e),
                       reinterpret_cast<uint8_t*>(&e) + sizeof(e));
            written++;
        }
    }
}

// ============================================================================
// CUBE write
// ============================================================================

static void write_cube(std::vector<uint8_t>& buf, const OgxmAnalysis* anal) {
    for (const auto& ce : anal->cube_evals) {
        CubeEntry entry = {};
        entry.game_index = ce.game_index;
        entry.ply_index = ce.ply_index;
        entry.type = ce.type;
        entry.no_double_equity = ce.no_double_eq;
        entry.double_take_equity = ce.double_take_eq;
        entry.double_pass_equity = ce.double_pass_eq;
        entry.win = ce.probs[0];
        entry.gammon_win = ce.probs[1];
        entry.bg_win = ce.probs[2];
        entry.gammon_loss = ce.probs[3];
        entry.bg_loss = ce.probs[4];
        entry.equity_loss = ce.equity_loss;
        entry.correct_action = ce.correct_action;
        entry.played_action = ce.played_action;
        entry.ply = ce.ply;
        entry.take_point = ce.take_point;
        entry.window_flags = ce.window_flags;

        buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&entry),
                   reinterpret_cast<uint8_t*>(&entry) + sizeof(entry));
    }
}

// ============================================================================
// SIGN write (per-analysis signature)
// ============================================================================

static void write_sign(std::vector<uint8_t>& buf, const OgxmSignature& sig) {
    SignFixed hdr = {};
    hdr.algorithm = sig.algorithm;
    hdr.key_id_len = static_cast<uint8_t>(std::min(sig.key_id.size(), static_cast<size_t>(255)));
    hdr.public_key_len = static_cast<uint8_t>(std::min(sig.public_key.size(), static_cast<size_t>(255)));
    hdr.signature_len = static_cast<uint8_t>(std::min(sig.signature.size(), static_cast<size_t>(255)));

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));
    buf.insert(buf.end(), sig.key_id.begin(), sig.key_id.begin() + hdr.key_id_len);
    buf.insert(buf.end(), sig.public_key.begin(), sig.public_key.begin() + hdr.public_key_len);
    buf.insert(buf.end(), sig.signature.begin(), sig.signature.begin() + hdr.signature_len);
}

// ============================================================================
// CLCK write
// ============================================================================

static IOResult write_clck(std::vector<uint8_t>& buf, const OgxmClock* clock) {
    ClockHeader hdr = {};
    hdr.reserve_ms = clock->reserve_ms;
    hdr.delay_ms = clock->delay_ms;
    hdr.increment_ms = clock->increment_ms;
    hdr.start_timestamp = clock->start_timestamp;
    hdr.flags = clock->flags;

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));

    if (clock->timestamps.size() < 2) {
        TimestampSeriesHeader ts_hdr = {};
        buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&ts_hdr),
                   reinterpret_cast<uint8_t*>(&ts_hdr) + sizeof(ts_hdr));
        return IOResult::SUCCESS;
    }

    if (clock->timestamps.size() - 1 > MAX_TOTAL_PLIES) return IOResult::LIMIT_EXCEEDED;

    uint32_t length = static_cast<uint32_t>(clock->timestamps.size() - 1);
    uint8_t small_bits = 6;
    uint32_t precision = 10;

    // Bound the unary MSB expansion BEFORE allocating/expanding anything.
    // The MSB blob writes `(delta >> small_bits)` set-bits plus one clear bit
    // per delta. A non-monotonic or attacker-crafted timestamp series would
    // otherwise underflow the unsigned delta and balloon into multi-GB of
    // unary bits (CPU + memory DoS on POST /matches/save).
    constexpr uint64_t MAX_MSB_BITS = 8ull * 1024 * 1024;  // 1 MB of unary bits

    std::vector<uint32_t> deltas(length);
    uint64_t total_msb_bits = 0;
    for (uint32_t i = 0; i < length; i++) {
        uint32_t t0 = clock->timestamps[i];
        uint32_t t1 = clock->timestamps[i + 1];
        if (t1 < t0) return IOResult::CORRUPT_DATA;   // non-monotonic
        uint32_t q = (t1 - t0) / precision;
        deltas[i] = q;
        total_msb_bits += (static_cast<uint64_t>(q) >> small_bits) + 1;
        if (total_msb_bits > MAX_MSB_BITS) return IOResult::FILE_TOO_LARGE;
    }

    uint32_t lsb_mask = (1U << small_bits) - 1;
    uint32_t fields_per_word = 64 / small_bits;
    uint32_t num_lsb_words = (length + fields_per_word - 1) / fields_per_word;

    std::vector<uint64_t> lsb_words(num_lsb_words, 0);
    std::vector<uint32_t> msb_values(length);

    for (uint32_t i = 0; i < length; i++) {
        uint32_t word_idx = i / fields_per_word;
        uint32_t field_idx = i % fields_per_word;
        lsb_words[word_idx] |= static_cast<uint64_t>(deltas[i] & lsb_mask) << (field_idx * small_bits);
        msb_values[i] = deltas[i] >> small_bits;
    }

    std::vector<uint8_t> msb_data;
    {
        size_t bit_pos = 0;
        auto set_bit = [&](bool v) {
            size_t byte_idx = bit_pos / 8;
            if (byte_idx >= msb_data.size()) msb_data.resize(byte_idx + 1, 0);
            if (v) msb_data[byte_idx] |= (1 << (bit_pos % 8));
            bit_pos++;
        };

        for (uint32_t i = 0; i < length; i++) {
            for (uint32_t j = 0; j < msb_values[i]; j++) set_bit(true);
            set_bit(false);
        }
    }

    TimestampSeriesHeader ts_hdr = {};
    ts_hdr.length = length;
    ts_hdr.small_bits = small_bits;
    ts_hdr.precision = precision;
    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&ts_hdr),
               reinterpret_cast<uint8_t*>(&ts_hdr) + sizeof(ts_hdr));

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(lsb_words.data()),
               reinterpret_cast<uint8_t*>(lsb_words.data()) + num_lsb_words * 8);

    buf.insert(buf.end(), msb_data.begin(), msb_data.end());
    return IOResult::SUCCESS;
}

// ============================================================================
// VIDO write
// ============================================================================

static IOResult write_vido(std::vector<uint8_t>& buf, const OgxmVideo* video) {
    if (video->marks.size() > MAX_TOTAL_PLIES) return IOResult::LIMIT_EXCEEDED;

    // Canonicalise: one mark per ply, in (game, ply) order. A ply has one place
    // in the recording, and the JSON form - where marks ride inline on the ply -
    // can express nothing else, so writing duplicates or a scrambled order would
    // just make the round trip disagree with itself. Later wins, which is what
    // a re-anchor of an already-marked ply means.
    std::vector<OgxmVideoMark> sorted = video->marks;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const OgxmVideoMark& a, const OgxmVideoMark& b) {
                         if (a.game_index != b.game_index) return a.game_index < b.game_index;
                         return a.ply_index < b.ply_index;
                     });
    // stable_sort keeps the caller's order within a ply, so of two marks on the
    // same one the second is the more recent.
    std::vector<OgxmVideoMark> marks;
    marks.reserve(sorted.size());
    for (const auto& m : sorted) {
        if (!marks.empty() && marks.back().game_index == m.game_index &&
            marks.back().ply_index == m.ply_index) {
            marks.back() = m;
        } else {
            marks.push_back(m);
        }
    }

    // Wall-clock times are absolute unix ms, far too wide for a per-mark uint32.
    // The earliest one becomes the base and the rest are deltas from it; taking
    // the MINIMUM (not the first) keeps every delta non-negative even when a
    // hand re-anchor left the marks out of wall-clock order.
    uint64_t base_wall_ms = 0;
    for (const auto& m : marks) {
        if (m.wall_ms == 0) continue;
        if (base_wall_ms == 0 || m.wall_ms < base_wall_ms) base_wall_ms = m.wall_ms;
    }

    // Hold the writer to the same rule the reader enforces, so a caller that
    // hands us an unusable URL loses the URL here rather than writing a file
    // whose own reader silently drops it.
    const std::string url = video_url_is_storable(video->url, video->kind)
                            ? video->url : std::string();

    VidoHeader hdr = {};
    hdr.version = VIDO_VERSION;
    hdr.kind = video->kind;
    hdr.flags = video->is_live ? VIDEO_FLAG_WAS_LIVE : 0;
    hdr.offset_ms = video->offset_ms;
    hdr.base_wall_ms = base_wall_ms;
    hdr.url_len = static_cast<uint16_t>(url.size());
    hdr.mark_count = static_cast<uint32_t>(marks.size());

    buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));
    buf.insert(buf.end(), url.begin(), url.end());

    for (const auto& m : marks) {
        VideoMarkEntry e = {};
        e.game_index = m.game_index;
        e.ply_index = m.ply_index;
        e.flags = m.hand_anchored ? VIDEO_MARK_FLAG_HAND_ANCHORED : 0;
        e.video_ms = m.video_ms;

        uint64_t delta = (base_wall_ms != 0 && m.wall_ms >= base_wall_ms)
                         ? m.wall_ms - base_wall_ms : VIDEO_WALL_DELTA_UNKNOWN;
        e.wall_delta_ms = (delta < VIDEO_WALL_DELTA_UNKNOWN)
                          ? static_cast<uint32_t>(delta) : VIDEO_WALL_DELTA_UNKNOWN;

        if (m.behind_live_ms < 0) {
            e.behind_live_s = VIDEO_BEHIND_LIVE_ABSENT;
        } else {
            uint32_t secs = static_cast<uint32_t>(m.behind_live_ms / 1000);
            e.behind_live_s = static_cast<uint16_t>(std::min(secs,
                static_cast<uint32_t>(VIDEO_BEHIND_LIVE_MAX)));
        }

        buf.insert(buf.end(), reinterpret_cast<uint8_t*>(&e),
                   reinterpret_cast<uint8_t*>(&e) + sizeof(e));
    }

    return IOResult::SUCCESS;
}

// ============================================================================
// Chunk writing helper
// ============================================================================

static void write_chunk(std::vector<uint8_t>& out, uint32_t type, uint16_t flags,
                        const uint8_t* data, size_t length) {
    ChunkHeader hdr = {};
    hdr.type = type;
    hdr.length = static_cast<uint32_t>(length);
    hdr.flags = flags;
    out.insert(out.end(), reinterpret_cast<uint8_t*>(&hdr),
               reinterpret_cast<uint8_t*>(&hdr) + sizeof(hdr));
    if (data && length > 0)
        out.insert(out.end(), data, data + length);
}

// ============================================================================
// Canonical signing payload
// ============================================================================

// Domain-separated message an analyser signs to prove authorship of an analysis.
// It binds (a) the match's actual moves and (b) the analysis content, so a
// signature cannot be transplanted onto a different match nor survive an edit of
// the evals. The SIGN chunk itself is excluded - it carries the signature, which
// can never be part of the message it signs. The "v1" tag lets the
// canonicalisation evolve without colliding with old signatures.
static constexpr char SIGNING_DOMAIN_TAG[] = "OGXM-ANAL-SIG-v1";

static void sha256_digest(const std::vector<uint8_t>& in, uint8_t out[32]) {
    ogx::ChecksumContext ctx;
    ogx::checksum_init(&ctx, ogx::ChecksumAlgo::SHA256);
    ogx::checksum_update(&ctx, in.data(), in.size());
    size_t n = 0;
    ogx::checksum_final(&ctx, out, &n);
}

std::vector<uint8_t> signing_payload(const OgxmMatch* match, size_t analysis_idx) {
    std::vector<uint8_t> payload;
    if (!match || analysis_idx >= match->analyses.size()) return payload;  // empty = invalid request

    // Digest of the match's moves: the GAME chunk bodies, in order. Player names
    // and other MHDR metadata are deliberately excluded so a rename does not
    // invalidate the signature.
    std::vector<uint8_t> games_bytes;
    for (const auto& g : match->games) write_game(games_bytes, &g);

    // Digest of this analysis's content, serialized exactly as it is stored
    // (ANAL fixed fields + model_id, EVAL, ALTS, CUBE) and nothing else.
    std::vector<uint8_t> anal_bytes;
    const auto& anal = match->analyses[analysis_idx];
    write_anal(anal_bytes, &anal);
    write_eval(anal_bytes, &anal);
    write_alts(anal_bytes, &anal);
    write_cube(anal_bytes, &anal);

    uint8_t games_digest[32], anal_digest[32];
    sha256_digest(games_bytes, games_digest);
    sha256_digest(anal_bytes, anal_digest);

    payload.insert(payload.end(), SIGNING_DOMAIN_TAG,
                   SIGNING_DOMAIN_TAG + sizeof(SIGNING_DOMAIN_TAG) - 1);  // tag without NUL
    payload.insert(payload.end(), games_digest, games_digest + 32);
    payload.insert(payload.end(), anal_digest, anal_digest + 32);
    return payload;
}

// ============================================================================
// Public API: save to buffer
// ============================================================================

IOResult save(const OgxmMatch* match, std::vector<uint8_t>* out) {
    out->clear();
    out->reserve(64 * 1024);

    // Enforce the same structural limits the reader enforces, before any chunk
    // is encoded (OGXM L8). Without these, write_mhdr's uint8 num_games and
    // write_game's uint16 num_plies silently wrap, and an over-MAX_GAMES /
    // over-MAX_PLIES match writes a file load() then rejects (or worse,
    // truncates). The string limits mirror read_mhdr's MAX_PLAYER_NAME gate so a
    // name does not silently truncate at the 1-byte length prefix.
    if (match->games.size() > MAX_GAMES) return IOResult::LIMIT_EXCEEDED;
    for (const auto& game : match->games) {
        if (game.plies.size() > MAX_PLIES_PER_GAME) return IOResult::LIMIT_EXCEEDED;
    }
    if (match->player_white.size() > MAX_PLAYER_NAME ||
        match->player_black.size() > MAX_PLAYER_NAME) {
        return IOResult::LIMIT_EXCEEDED;
    }
    if (match->analyses.size() > MAX_ANALYSES) return IOResult::LIMIT_EXCEEDED;

    uint32_t header_flags = 0;
    if (!match->analyses.empty()) header_flags |= HEADER_FLAG_HAS_ANALYSIS;

    // A set-position ply needs a v1.1 reader; one that carries dice (an illegal
    // play, v1.2) needs a v1.2 reader so older readers reject the extra dice byte
    // instead of misparsing the board. Ordinary matches stay v1.0-readable.
    uint16_t min_reader_minor = 0;
    for (const auto& game : match->games) {
        for (const auto& ply : game.plies) {
            if (ply.action_id != ACTION_SET_POSITION) continue;
            bool has_dice = ply.set_d1 >= 1 && ply.set_d1 <= 6 &&
                            ply.set_d2 >= 1 && ply.set_d2 <= 6;
            if (has_dice) { min_reader_minor = 2; break; }
            min_reader_minor = 1;  // keep scanning; a later ply may still need v1.2
        }
        if (min_reader_minor >= 2) break;
    }
    // More than one analysis block needs a v1.3 reader: older readers reject the
    // second ANAL outright. A single analysis - even a signed one - stays
    // backward-readable (the SIGN chunk is ancillary and simply skipped), so we
    // do NOT raise min_reader for the signature alone.
    if (match->analyses.size() > 1)
        min_reader_minor = std::max<uint16_t>(min_reader_minor, MIN_READER_MINOR_MULTI_ANALYSIS);

    FileHeader file_hdr = {};
    file_hdr.magic = OGXM_MAGIC;
    file_hdr.version_major = VERSION_MAJOR;
    file_hdr.version_minor = VERSION_MINOR;
    file_hdr.min_reader_major = VERSION_MAJOR;
    file_hdr.min_reader_minor = min_reader_minor;
    file_hdr.file_size = 0;
    file_hdr.flags = header_flags;

    out->insert(out->end(), reinterpret_cast<uint8_t*>(&file_hdr),
                reinterpret_cast<uint8_t*>(&file_hdr) + sizeof(file_hdr));

    {
        std::vector<uint8_t> mhdr_data;
        write_mhdr(mhdr_data, match);
        write_chunk(*out, CHUNK_MHDR, CHUNK_FLAG_CRITICAL, mhdr_data.data(), mhdr_data.size());
    }

    for (const auto& game : match->games) {
        std::vector<uint8_t> game_data;
        write_game(game_data, &game);
        write_chunk(*out, CHUNK_GAME, CHUNK_FLAG_CRITICAL, game_data.data(), game_data.size());
    }

    // One [ANAL, EVAL?, ALTS?, CUBE?, SIGN?] group per analysis, in order. On
    // read, each EVAL/ALTS/CUBE/SIGN binds to the most recent ANAL, so the groups
    // stay independent. A single analysis emits exactly the pre-v1.3 byte layout.
    for (const auto& anal : match->analyses) {
        {
            std::vector<uint8_t> anal_data;
            write_anal(anal_data, &anal);
            write_chunk(*out, CHUNK_ANAL, 0, anal_data.data(), anal_data.size());
        }

        if (!anal.checker_evals.empty()) {
            std::vector<uint8_t> eval_data;
            write_eval(eval_data, &anal);
            write_chunk(*out, CHUNK_EVAL, 0, eval_data.data(), eval_data.size());
        }

        {
            bool has_alts = false;
            for (const auto& e : anal.checker_evals) {
                if (!e.alternatives.empty()) { has_alts = true; break; }
            }
            if (has_alts) {
                std::vector<uint8_t> alts_data;
                write_alts(alts_data, &anal);
                write_chunk(*out, CHUNK_ALTS, 0, alts_data.data(), alts_data.size());
            }
        }

        if (!anal.cube_evals.empty()) {
            std::vector<uint8_t> cube_data;
            write_cube(cube_data, &anal);
            write_chunk(*out, CHUNK_CUBE, 0, cube_data.data(), cube_data.size());
        }

        if (anal.signature.has_value()) {
            std::vector<uint8_t> sign_data;
            write_sign(sign_data, anal.signature);
            write_chunk(*out, CHUNK_SIGN, 0, sign_data.data(), sign_data.size());
        }
    }

    if (match->clock.has_value()) {
        std::vector<uint8_t> clck_data;
        IOResult cres = write_clck(clck_data, &match->clock.value());
        if (cres != IOResult::SUCCESS) return cres;
        write_chunk(*out, CHUNK_CLCK, 0, clck_data.data(), clck_data.size());
    }

    // An empty video (no URL and no marks) writes nothing: a match that was
    // never transcribed from a recording must not grow a chunk.
    if (match->video.has_value() && match->video->has_value()) {
        std::vector<uint8_t> vido_data;
        IOResult vres = write_vido(vido_data, &match->video.value());
        if (vres != IOResult::SUCCESS) return vres;
        write_chunk(*out, CHUNK_VIDO, 0, vido_data.data(), vido_data.size());
    }

    size_t csum_chunk_start = out->size();
    {
        CsumChunkHeader csum_hdr = {};
        csum_hdr.algorithm = static_cast<uint32_t>(ogx::ChecksumAlgo::CRC32);

        std::vector<uint8_t> csum_data;
        csum_data.insert(csum_data.end(), reinterpret_cast<uint8_t*>(&csum_hdr),
                         reinterpret_cast<uint8_t*>(&csum_hdr) + sizeof(csum_hdr));
        csum_data.resize(sizeof(csum_hdr) + 4, 0);

        write_chunk(*out, CHUNK_CSUM, CHUNK_FLAG_CRITICAL, csum_data.data(), csum_data.size());
    }

    // Guard the uint32 file_size cast: bound total size before the End marker
    // is appended, so a large analysis/clock payload can never silently wrap.
    size_t total_size = out->size() + sizeof(EndMarker);
    if (total_size > MAX_FILE_SIZE) return IOResult::FILE_TOO_LARGE;
    uint32_t file_size = static_cast<uint32_t>(total_size);
    EndMarker end = {END_MAGIC, file_size};
    out->insert(out->end(), reinterpret_cast<uint8_t*>(&end),
                reinterpret_cast<uint8_t*>(&end) + sizeof(end));

    memcpy(out->data() + offsetof(FileHeader, file_size), &file_size, sizeof(file_size));

    ogx::ChecksumContext ctx;
    ogx::checksum_init(&ctx, ogx::ChecksumAlgo::CRC32);
    ogx::checksum_update(&ctx, out->data(), csum_chunk_start);
    uint8_t checksum[32] = {};
    size_t checksum_len;
    ogx::checksum_final(&ctx, checksum, &checksum_len);

    size_t crc_value_offset = csum_chunk_start + sizeof(ChunkHeader) + sizeof(CsumChunkHeader);
    memcpy(out->data() + crc_value_offset, checksum, 4);

    if (out->size() > MAX_FILE_SIZE) return IOResult::FILE_TOO_LARGE;

    return IOResult::SUCCESS;
}

// ============================================================================
// File I/O wrapper (load_file is the frozen reader's, ogxm_v1_read.cpp)
// ============================================================================

IOResult save_file(const OgxmMatch* match, const char* path) {
    std::vector<uint8_t> data;
    IOResult res = save(match, &data);
    if (res != IOResult::SUCCESS) return res;

    FILE* f = fopen(path, "wb");
    if (!f) return IOResult::WRITE_ERROR;

    if (fwrite(data.data(), 1, data.size(), f) != data.size()) {
        fclose(f);
        return IOResult::WRITE_ERROR;
    }
    fclose(f);
    return IOResult::SUCCESS;
}

}  // namespace ogxm
