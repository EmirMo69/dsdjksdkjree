#pragma once

#include <cstdint>
#include <cstddef>

namespace ogx {
namespace nn {
namespace format {

// File magic and version
constexpr uint32_t OGXF_MAGIC = 0x4658474F;  // "OGXF" read as little-endian uint32
constexpr uint16_t VERSION_MAJOR = 1;
// 1: additive EXH1 chunk (EXPERT_MODE_H1); min_reader_minor stays 0
// 2: FEAT aux block bitmask. A file that sets no bit is byte-identical to a
//    version-1 file and keeps min_reader_minor 0; one that sets a bit carries
//    input columns a version-1 reader would not count, so it raises
//    min_reader_minor to MIN_READER_MINOR_AUX_BLOCKS.
// 3: the wide output axis AND the per-slot output activation. A file whose
//    final LAYR entry carries more than LEGACY_OUTPUT_SIZE outputs, or whose
//    NETW.reserved[2] names a slot as LINEAR. Two INDEPENDENT axes, both
//    silently wrong under a 1.0-1.2 reader, and both produced from this version
//    on: `edit_model widen-output` writes the first together with the mask that
//    must come with it. Such a reader would size a legacy-wide output layer and
//    mis-parse the weight stream from there on, or sigmoid a slot the writer
//    meant to be linear and hand back a plausible number in [0,1].
//
//    min_reader_minor_for() names 3 for either axis, and KEEPS naming it after
//    this bump. The stamp and the version are different statements: the stamp
//    says "you need a 1.3 reader", the version says "I am one", and only the
//    second moved here. Lowering MIN_READER_MINOR_WIDE_OUTPUT, or relaxing the
//    `>` in min_reader_minor_for_outputs(), would make a wide file claim a
//    readability every 1.2 reader lacks, the shipped browser WASM included.
constexpr uint16_t VERSION_MINOR = 3;

// The legacy .bin magics (NNF6 / NNF8 / NNF9) lived here. That format was a
// raw dump of NNEvalNetwork, so the file layout was the struct layout and any
// change to the struct silently reinterpreted old files. Retired; OGXF is the
// only model format. Do not reintroduce these values as a fallback path.

// Chunk type codes (4-char codes as uint32, little-endian)
// "ABCD" = 'A' + ('B'<<8) + ('C'<<16) + ('D'<<24)
constexpr uint32_t CHUNK_NETW = 0x5754454E;  // "NETW" - critical
constexpr uint32_t CHUNK_FEAT = 0x54414546;  // "FEAT" - critical
constexpr uint32_t CHUNK_LAYR = 0x5259414C;  // "LAYR" - critical
constexpr uint32_t CHUNK_WGHT = 0x54484757;  // "WGHT" - critical
constexpr uint32_t CHUNK_EXPR = 0x52505845;  // "EXPR" - ancillary
constexpr uint32_t CHUNK_ROUT = 0x54554F52;  // "ROUT" - ancillary (router features for MoE gate)
constexpr uint32_t CHUNK_META = 0x4154454D;  // "META" - ancillary
constexpr uint32_t CHUNK_SIGN = 0x4E474953;  // "SIGN" - ancillary
constexpr uint32_t CHUNK_CSUM = 0x4D555343;  // "CSUM" - critical
constexpr uint32_t CHUNK_MXOE = 0x454F584D;  // "MXOE" - critical (Mixture of Experts)
constexpr uint32_t CHUNK_ENSR = 0x52534E45;  // "ENSR" - critical (Ensemble Router)
constexpr uint32_t CHUNK_SUBN = 0x4E425553;  // "SUBN" - critical (Sub-Network)
constexpr uint32_t CHUNK_DINP = 0x504E4944;  // "DINP" - critical (Dense Input weights, for non-NNUE nets)
constexpr uint32_t CHUNK_ACTL = 0x4C544341;  // "ACTL" - critical when activation==PIECEWISE_LINEAR_LUT (Activation LUT)
constexpr uint32_t CHUNK_EXH1 = 0x31485845;  // "EXH1" - ancillary (Expert->Hidden1 projection W_e2h1, EXPERT_MODE_H1)
constexpr uint32_t CHUNK_CUBE = 0x45425543;  // "CUBE" - ancillary (per-class Janowski cube efficiency, T31)
constexpr uint32_t CHUNK_CEQH = 0x48514543;  // "CEQH" - ancillary (per-sub-net learned cubeful-equity heads, T32)
constexpr uint32_t CHUNK_QUAN = 0x4E415551;  // "QUAN" - critical (quantization descriptor, one per network)
constexpr uint32_t END_MAGIC  = 0x21444E45;  // "END!"

// Encoding types
// 0-3: sparse NNUE-style encodings with optional accumulator deltas
// 4:   dense float input vector (e.g. Tesauro / Extended import layouts) — no accumulator path
enum class EncodingType : uint8_t {
    N_HOT = 0,                  // Cumulative: N checkers activates levels 1..N
    ONE_HOT = 1,                // Exclusive: N checkers activates only level N
    ONE_HOT_IMPLICIT_ZERO = 2,  // 1-hot with level 0 implicit everywhere
    N_HOT_EXPLICIT_ZERO = 3,    // N-hot with level 0 explicit everywhere
    DENSE_FLOAT = 4             // Dense float input vector (NNUE disabled)
};

// Dense input feature layout (used when EncodingType::DENSE_FLOAT). Identifies
// which import encoding produced the float vector. Integer values are a binary
// contract (persisted in the FEAT chunk) — never renumber. The "_A" / "_B"
// suffixes distinguish two same-shape import encodings that differ numerically.
// This build implements none of them: a model whose FEAT chunk declares
// DENSE_FLOAT is refused at load time (see nn_dense_layout_supported).
enum class DenseFeatureLayout : uint8_t {
    DENSE_TESAURO_196        = 0,  // Tesauro 196 (pure-race)
    DENSE_EXTENDED_244       = 1,  // Tesauro 196 + 22 structural helpers per side
    DENSE_PERSPECTIVE_196    = 2,  // Perspective 196 (mirror on perspective arg)
    DENSE_CUBEFUL_199        = 3,  // Perspective 196 + 3-feature cube one-hot
    // Import family A
    DENSE_CONTACT_250_A         = 4,  // 200 base + 50 contact-expert features
    DENSE_CRASHED_250_A         = 5,  // same shape as CONTACT_250_A, crashed variant
    DENSE_RACE_214            = 6,  // 200 base + 14 race features per side
    DENSE_PRUNING_200         = 7,  // 200 base alone (move-filter networks)
    // Import family B
    DENSE_CONTACT_250_B            = 8,  // 200 base + 50 expert (×2 perspectives)
    DENSE_CRASHED_250_B            = 9,  // crashed-class: SAME encoding as DENSE_CONTACT_250_B (cubeless path uses the contact extractor; the crashed *weights* differ)
    DENSE_RACE_218               = 10, // 2 × 109 block layout (NOT base+expert)
    DENSE_SPECIAL_252            = 11, // 200 base + 50 expert + 2 HyperGammon features
    CUSTOM                    = 0xFF
};

// Activation functions
enum class Activation : uint8_t {
    CLIPPED_RELU = 0,  // max(0, min(x, 6))
    RELU = 1,          // max(0, x)
    SIGMOID = 2,       // 1 / (1 + exp(-x))
    TANH = 3,          // tanh(x)
    LINEAR = 4,        // x
    LEAKY_RELU = 5,    // x if x > 0 else 0.01x
    PIECEWISE_LINEAR_LUT = 6  // y = slope * x + intercept on per-network LUT segment
};

// Layer types
enum class LayerType : uint8_t {
    DENSE = 0,   // Fully connected layer
    SPARSE = 1   // For NNUE-style input layer
};

// Weight data formats
enum class WeightFormat : uint32_t {
    FLOAT32 = 0,        // IEEE 754 single precision
    FLOAT16 = 1,        // IEEE 754 half precision
    BFLOAT16 = 2,       // Brain floating point
    INT8_QUANTIZED = 3  // Quantized with scale factor
};

// Checksum algorithms
enum class ChecksumAlgo : uint32_t {
    CRC32 = 0,   // CRC-32 (ISO 3309)
    XXH32 = 1,   // xxHash 32-bit
    XXH64 = 2,   // xxHash 64-bit
    SHA256 = 3   // SHA-256 (recommended)
};

// Signature algorithms
enum class SignatureAlgo : uint32_t {
    ED25519 = 0,      // Ed25519 (recommended)
    ECDSA_P256 = 1,   // ECDSA with P-256 curve
    RSA_PSS_2048 = 2  // RSA-PSS with 2048-bit key
};

// Chunk flags
constexpr uint16_t CHUNK_FLAG_CRITICAL = 0x0001;     // Must understand to use file
constexpr uint16_t CHUNK_FLAG_SAFE_TO_COPY = 0x0002; // Preserve when editing

// Header flags
constexpr uint32_t HEADER_FLAG_HAS_SIGNATURE = 0x0001;
constexpr uint32_t HEADER_FLAG_HAS_EXPERT = 0x0002;
constexpr uint32_t HEADER_FLAG_HAS_MOE = 0x0004;
constexpr uint32_t HEADER_FLAG_HAS_ENSEMBLE = 0x0008;

// Security limits
constexpr size_t MAX_FILE_SIZE = 100 * 1024 * 1024;   // 100 MB
constexpr size_t MAX_CHUNK_SIZE = 50 * 1024 * 1024;   // 50 MB
constexpr size_t MAX_CHUNKS = 100;
constexpr size_t MAX_LAYERS = 16;
constexpr size_t MAX_LAYER_SIZE = 4096;
constexpr float MAX_WEIGHT_MAGNITUDE = 1e6f;

// Expert feature IDs (16-bit)
namespace expert_id {
    constexpr uint16_t PIP_COUNT_US        = 0x0001;
    constexpr uint16_t PIP_COUNT_OPP       = 0x0002;
    constexpr uint16_t BLOT_COUNT_US       = 0x0003;
    constexpr uint16_t BLOT_COUNT_OPP      = 0x0004;
    constexpr uint16_t PRIME_LENGTH_US     = 0x0005;
    constexpr uint16_t PRIME_LENGTH_OPP    = 0x0006;
    constexpr uint16_t ANCHOR_COUNT_US     = 0x0007;
    constexpr uint16_t ANCHOR_COUNT_OPP    = 0x0008;
    constexpr uint16_t CONTACT             = 0x0009;
    constexpr uint16_t RACE_LEADER         = 0x000A;
    constexpr uint16_t BUILDERS_US         = 0x000B;
    constexpr uint16_t BUILDERS_OPP        = 0x000C;
    constexpr uint16_t HOME_BOARD_POINTS_US  = 0x000D;
    constexpr uint16_t HOME_BOARD_POINTS_OPP = 0x000E;
    constexpr uint16_t TIMING_US           = 0x000F;
    constexpr uint16_t TIMING_OPP          = 0x0010;
    constexpr uint16_t ANCHOR_POSITION_US  = 0x0011;
    constexpr uint16_t ANCHOR_POSITION_OPP = 0x0012;
    // Phase/tactical features (0x0020+)
    constexpr uint16_t TRAPPED_US          = 0x0020;  // Checkers with no single-die escape
    constexpr uint16_t TRAPPED_OPP         = 0x0021;
    constexpr uint16_t HAS_ADVANCED_ANCHOR_US  = 0x0022;  // Has anchor on opp's 4/5/bar point
    constexpr uint16_t HAS_ADVANCED_ANCHOR_OPP = 0x0023;  // Opp has anchor on our 4/5/bar point
    constexpr uint16_t BAR_COUNT_US            = 0x0024;  // Our checkers on the bar
    constexpr uint16_t BAR_COUNT_OPP           = 0x0025;  // Opponent checkers on the bar
    constexpr uint16_t BORNE_OFF_US            = 0x0026;  // Our checkers borne off
    constexpr uint16_t BORNE_OFF_OPP           = 0x0027;  // Opponent checkers borne off
    constexpr uint16_t MAX_PIP_DIST_US         = 0x0028;  // Our max checker pip distance (incl. bar=25). <=6 means all in home.
    constexpr uint16_t MAX_PIP_DIST_OPP        = 0x0029;  // Opponent max checker pip distance.
    constexpr uint16_t HAS_LOW_ANCHOR_US       = 0x002A;  // Has anchor on opp's 1/2/3 point (deep — backgame setup)
    constexpr uint16_t HAS_LOW_ANCHOR_OPP      = 0x002B;  // Opp has anchor on our 1/2/3 point
    // Meta features (0x0030+)
    constexpr uint16_t PERSPECTIVE         = 0x0030;  // Side to move (0=White, 1=Black)
    constexpr uint16_t ATTACK_CONTAIN      = 0x0031;  // Active blitz or >=4 prime trapping an opponent checker
    // Game-plan routing features (0x0040+)
    constexpr uint16_t GAME_PLAN_PLAYER        = 0x0040;  // game-plan classifier: 0..4
    constexpr uint16_t GAME_PLAN_PAIR_INDEX    = 0x0041;  // 17-NN router index: 0..16
    constexpr uint16_t GAME_PLAN_PAIR_INDEX_BG = 0x0042;  // 19-NN backgame-aware router: 0..18
    // Position-class routing features (0x0043+)
    constexpr uint16_t POS_CLASS_NET_3     = 0x0043;  // 3-net router: 0=contact, 1=race, 2=crashed
    constexpr uint16_t POS_CLASS_NET_4        = 0x0044;  // 4-net router: 0=contact, 1=race, 2=crashed, 3=special
    // Contact-family structural expert features (the `ef_*` family, 25 slots,
    // each us/opp). The contact extractor's k-th per-frame feature is exposed as
    // two OGX experts:
    //   us  = CONTACT_EXPERT_BASE + 2k   (frame(me, opp)[k])
    //   opp = CONTACT_EXPERT_BASE + 2k+1 (frame(opp, me)[k])
    // for k in 0..24, so the block spans 0x0050..0x0081.
    constexpr uint16_t CONTACT_EXPERT_BASE  = 0x0050;
    // Extended contact-expert features that are NOT already covered by the
    // primary contact frame (the `ef_*` block above). 10 frame slots, each
    // us/opp → 20 contiguous ids 0x0090..0x00A3. Local index L maps to a frame
    // slot via the table in nn_expert_registry.cpp:
    //   us  = CONTACT_EXPERT_EXT_BASE + 2L, opp = +2L+1.
    // The features bit-identical to the primary frame are deliberately not
    // re-registered (verified over standard.tsv).
    constexpr uint16_t CONTACT_EXPERT_EXT_BASE = 0x0090;
    // ---- Extended derived-scalar experts (0x00B0+) -------------------------
    // Each delegates to the SAME computation as the matching dense layout
    // (bit-identical by construction).
    //
    // Extended structural helpers: 22 slots × {us, opp} = 44 contiguous ids
    // (0x00B0..0x00DB). Slot K: us = BASE + 2K, opp = BASE + 2K+1, K in 0..21.
    // Reproduces the 22 helper components of the Extended-244 dense layout.
    constexpr uint16_t EXTENDED_HELPER_BASE = 0x00B0;
    // Race derived-scalar experts: 4 metrics × {us, opp} = 8 ids (0x00E0..0x00E7).
    // Metric m: us = BASE + 2m, opp = BASE + 2m+1. m=0 nCross/10, m=1 tier-
    // weighted, m=2 pip-weighted sum, m=3 (pip+count) scaled.
    // Reproduce the scalar TAIL of the race dense layouts (the positional point
    // one-hots / men-off thermometers stay in the dense/sparse-input layer).
    constexpr uint16_t RACE_SCALAR_BASE = 0x00E0;
    // HyperGammon back-exposure: 1 metric × {us, opp} = 2 ids (0x00E8, 0x00E9).
    // Reproduces the +2 derived scalar of the special-252 dense layout.
    constexpr uint16_t HYPERGAMMON_EXPERT_BASE = 0x00E8;
    // Crashed OFF-ramp experts: 3 slots × {us, opp} = 6 ids (0x00EA..0x00EF).
    // Reproduce the borne-off ramp the CRASHED dense layout's
    // OFF group uses (breakpoints 5/10, denom 5) — distinct from the contact
    // `menOffNonCrashed` ramp surfaced by the CONTACT_EXPERT_EXT off_contact slots.
    // Slot K: us = BASE + 2K, opp = BASE + 2K+1, K in 0..2. Origin in
    constexpr uint16_t CRASHED_OFF_BASE    = 0x00EA;
    constexpr uint16_t INVALID             = 0xFFFF;
}

// Packed structures for file I/O
#pragma pack(push, 1)

struct FileHeader {
    uint32_t magic;           // "OGXF" as little-endian uint32
    uint16_t version_major;   // Format version major (1)
    uint16_t version_minor;   // Format version minor (0)
    uint16_t min_reader_major; // Minimum reader version major
    uint16_t min_reader_minor; // Minimum reader version minor
    uint32_t file_size;       // Total file size in bytes
    uint32_t flags;           // Header flags
};
static_assert(sizeof(FileHeader) == 20, "FileHeader must be 20 bytes");

struct ChunkHeader {
    uint32_t type;       // Chunk type (4-char code as uint32)
    uint32_t length;     // Chunk data length (excludes 12-byte header)
    uint16_t flags;      // CHUNK_FLAG_CRITICAL, CHUNK_FLAG_SAFE_TO_COPY
    uint16_t reserved;   // Must be 0
};
static_assert(sizeof(ChunkHeader) == 12, "ChunkHeader must be 12 bytes");

struct NetwChunk {
    uint8_t encoding_style;    // 0=N-hot, 1=1-hot (high-level style)
    uint8_t num_layers;        // Number of layers (including output)
    uint8_t hidden_activation; // Activation for hidden layers
    uint8_t output_activation; // Activation for output layer
    uint16_t input_size;       // Input feature count
    uint16_t output_size;      // Output size (always 5 for backgammon)
    uint32_t param_count;      // Total parameter count
    uint8_t output_mode;       // 0=nested (default), 1=independent
    uint8_t reserved[3];       // reserved[0]=num_outputs (0→5 for compat), rest must be 0
};
static_assert(sizeof(NetwChunk) == 16, "NetwChunk must be 16 bytes");

// Feature encoding configuration (FEAT chunk)
struct FeatChunk {
    uint8_t encoding_style;         // 0=N-hot, 1=1-hot
    uint8_t pip_levels;             // Checker levels per point (1-15, typically 8)
    uint8_t bar_levels;             // Checker levels for bar (1-15, typically 8)
    uint8_t borne_off_levels;       // Levels for borne-off (1-16, typically 15)
    uint8_t pip_zero_explicit;      // 1 if level-0 feature for empty points
    uint8_t bar_zero_explicit;      // 1 if level-0 feature for empty bar
    uint8_t borne_off_zero_explicit; // 1 if level-0 feature for 0 borne-off
    uint8_t aux_blocks;             // Aux feature block bitmask (see AUX_BLOCK_*)
};
static_assert(sizeof(FeatChunk) == 8, "FeatChunk must be 8 bytes");

struct LayrChunkHeader {
    uint8_t num_layers;   // Number of layer entries
    uint8_t reserved1;    // Must be 0
    uint16_t reserved2;   // Must be 0
};
static_assert(sizeof(LayrChunkHeader) == 4, "LayrChunkHeader must be 4 bytes");

struct LayerDef {
    uint16_t input_size;   // Neurons from previous layer or input features
    uint16_t output_size;  // Neurons in this layer
    uint8_t layer_type;    // LayerType enum
    uint8_t activation;    // 0xFF = use default from NETW
    uint16_t flags;        // Reserved, must be 0
};
static_assert(sizeof(LayerDef) == 8, "LayerDef must be 8 bytes");

struct WghtChunkHeader {
    uint32_t weight_format;  // WeightFormat enum
    uint32_t weight_count;   // Total number of weights
    float float_sentinel;    // Must be 1.0f (0x3F800000) - validates IEEE 754
};
static_assert(sizeof(WghtChunkHeader) == 12, "WghtChunkHeader must be 12 bytes");

struct ExprChunkHeader {
    uint16_t num_features;  // Number of expert features
    uint16_t hidden_size;   // Expert hidden layer size (0 = direct to output)
};
static_assert(sizeof(ExprChunkHeader) == 4, "ExprChunkHeader must be 4 bytes");

// Router feature configuration (ROUT chunk) - separate from expert features for MoE gate
// If present, the MoE gate uses these features for routing instead of expert features
// Followed by: feature_ids (num_features * uint16_t)
struct RoutChunkHeader {
    uint16_t num_features;  // Number of router features (0 = use expert features)
    uint16_t reserved;      // Must be 0
};
static_assert(sizeof(RoutChunkHeader) == 4, "RoutChunkHeader must be 4 bytes");

struct SignChunkHeader {
    uint32_t algorithm;      // SignatureAlgo enum
    uint16_t key_id_length;  // Length of key identifier
    // Followed by: key_id (key_id_length bytes), signature_length (2 bytes), signature
};
static_assert(sizeof(SignChunkHeader) == 6, "SignChunkHeader must be 6 bytes");

struct CsumChunkHeader {
    uint32_t algorithm;  // ChecksumAlgo enum
    // Followed by checksum bytes (size depends on algorithm)
};
static_assert(sizeof(CsumChunkHeader) == 4, "CsumChunkHeader must be 4 bytes");

// Dense Input weight chunk (DINP)
// Used for networks with EncodingType::DENSE_FLOAT. Stores the
// input -> hidden1 weight matrix and the dense input layout tag.
// The hidden1 bias vector lives in the WGHT chunk alongside other biases.
//
// Followed by: weight_count * sizeof(weight_format) bytes of weights,
//   stored row-major as W[dense_input_size][hidden1_size].
struct DinpChunkHeader {
    uint16_t dense_input_size;  // Number of dense float inputs (1..MAX)
    uint16_t hidden1_size;      // Hidden1 size this weight matrix targets
    uint8_t  layout;            // DenseFeatureLayout enum value
    uint8_t  reserved[3];       // Must be 0
    uint32_t weight_format;     // WeightFormat enum (must be FLOAT32 for now)
    uint32_t weight_count;      // = dense_input_size * hidden1_size
    float    float_sentinel;    // Must be 1.0f
};
static_assert(sizeof(DinpChunkHeader) == 20, "DinpChunkHeader must be 20 bytes");

// Hybrid hidden1 expert weight chunk (EXH1) — ancillary.
// Stores the expert -> hidden1 projection matrix W_e2h1 for EXPERT_MODE_H1
// networks. Presence implies expert_mode == EXPERT_MODE_H1 (NETW.reserved[1]
// is the authoritative flag; this chunk carries the weights). Old readers skip
// it as ancillary and run the net as NONE/H2 (ignoring the expert-h1 signal).
// Mirrors the 20-byte DinpChunkHeader layout.
//
// Followed by: weight_count floats, stored row-major as
//   W[expert_input_size][hidden1_size].
struct Exh1ChunkHeader {
    uint16_t expert_input_size;  // Number of expert features (1..NN_MAX_EXPERT_FEATURES)
    uint16_t hidden1_size;       // Hidden1 size this matrix targets
    uint8_t  reserved[4];        // Must be 0
    uint32_t weight_format;      // WeightFormat enum (must be FLOAT32 for now)
    uint32_t weight_count;       // = expert_input_size * hidden1_size
    float    float_sentinel;     // Must be 1.0f
};
static_assert(sizeof(Exh1ChunkHeader) == 20, "Exh1ChunkHeader must be 20 bytes");

// Mixture of Experts configuration and weights (MXOE chunk)
// Followed by gate weights and per-expert head weights (all float32)
struct MxoeChunkHeader {
    uint8_t  num_experts;         // K: number of expert heads (2-4)
    uint8_t  top_k;               // Training top_k (1 ≤ top_k ≤ K)
    uint8_t  inference_top_k;     // Inference top_k (0 = same as top_k)
    uint8_t  straight_through;    // 1 = STE enabled
    uint16_t h1_size;             // h1 size for expert heads
    uint16_t h2_size;             // h2 (head) size per expert
    uint16_t expert_hidden_size;  // expert_hidden projection size
    uint16_t gate_hidden_size;    // Gate MLP hidden size (0 = direct linear)
    uint16_t num_gate_features;   // Number of features for gate input
    uint16_t router_mode;         // 0=learned (default), 1=hardcoded rule-based routing
    float    gate_temperature;    // Softmax temperature
    float    load_balance_lambda; // Load balancing coefficient
    float    auxiliary_lambda;    // Auxiliary loss coefficient
    float    selection_lambda;    // Selection loss coefficient
};
static_assert(sizeof(MxoeChunkHeader) == 32, "MxoeChunkHeader must be 32 bytes");

// Ensemble Router configuration (ENSR chunk)
// Defines routing rules that map positions to sub-networks
struct EnsrChunkHeader {
    uint8_t  num_networks;         // N (1-8)
    uint8_t  default_network;      // Index for unmatched positions
    uint8_t  num_rules;            // Number of routing rules (0-16)
    uint8_t  num_router_features;  // Number of router features
    uint8_t  reserved[4];
};
static_assert(sizeof(EnsrChunkHeader) == 8, "EnsrChunkHeader must be 8 bytes");

// Sub-Network container (SUBN chunk)
// Wraps an embedded network with its own NETW/FEAT/LAYR/WGHT/EXPR/ROUT/MXOE sub-chunks
struct SubnChunkHeader {
    uint8_t  network_index;        // Which network (0-based)
    uint8_t  name_length;          // Length of name string (UTF-8, no null terminator)
    uint8_t  reserved[6];
};
static_assert(sizeof(SubnChunkHeader) == 8, "SubnChunkHeader must be 8 bytes");

// Per-class cube-efficiency chunk (CUBE) — ancillary.
// Carries the fitted Janowski cube efficiency per position class (T31), so the
// calibration travels with the weights it was fit against. Old readers skip it
// (ancillary) and fall back to the global DEFAULT_CUBE_EFFICIENCY.
//
// Followed by num_classes entries, each: uint8 name_length, name bytes (UTF-8,
// no terminator), float32 efficiency.
struct CubeChunkHeader {
    uint16_t version;      // CUBE chunk version (1)
    uint16_t num_classes;  // Number of per-class entries that follow
    float    default_x;    // Fallback efficiency for unlisted classes
};
static_assert(sizeof(CubeChunkHeader) == 8, "CubeChunkHeader must be 8 bytes");

// Per-sub-network learned cubeful-equity heads chunk (CEQH) — ancillary (T32).
// Carries small MLP heads (one per ensemble sub-network, in route-index order)
// that map a sub-net's hidden1 activation to the three per-unit cubeful equities
// (centered / we-own / opponent-owns) — a learned replacement for Janowski at
// the cube decision. Old readers skip it (no CRITICAL flag) and fall back to
// Janowski, which is what this build does: it reads the chunk's shape but has
// no head implementation.
//
// Version 2 follows the header with the set-wide fit record, which says what the
// three outputs MEAN and where they may be believed:
//   uint16 mode;     // 0 absolute, 1 free residual, 2 monotone residual
//   float  x;        // Janowski efficiency the residual modes compose against
//   float  win_lo, win_hi;  // doubler win window the fit covers; outside it no
//                           // head applies and the decision is Janowski's
//   uint16 pool_index;      // 0xFFFF = one head per routed sub-net; otherwise
//                           // the single head every position is read from
// Version 1 has no fit record and its heads are absolute and ungated.
//
// Then num_heads entries in sub-network-index order, each:
//   uint16 in_dim;   // hidden1_size of that sub-net (0 if no head for it)
//   uint16 present;  // 1 if a head's weights follow, 0 = this sub-net has none
//   if present: float W1[hidden_dim*in_dim], b1[hidden_dim],
//               float W2[num_outputs*hidden_dim], b2[num_outputs]
struct CeqhChunkHeader {
    uint16_t version;      // CEQH chunk version (2; 1 = absolute, ungated)
    uint16_t num_heads;    // sub-network count (heads in route-index order)
    uint16_t hidden_dim;   // head hidden width (Hh), shared across heads
    uint16_t num_outputs;  // 3 (centered / we-own / opponent-owns)
};
static_assert(sizeof(CeqhChunkHeader) == 8, "CeqhChunkHeader must be 8 bytes");

// Quantization descriptor (QUAN chunk) - critical.
// Present exactly when WGHT.weight_format is INT8_QUANTIZED, and written BEFORE
// WGHT so a single-pass reader knows each layer's storage width before it meets
// the bytes. Carries one entry per HIDDEN layer, entry 0 being the sparse input
// layer; the output layer is float on every tier and has no entry (plan section
// 3.4). No requantization multiplier or shift: the mode-I dequantize-activate
// step is done in float from the two scales, so there is nothing to store.
//
// Followed by num_layers QuanLayerEntry, then corpus_length bytes of
// calibration corpus name, then excluded_length bytes of excluded-set name
// (both UTF-8, no terminator). See src/nn/nn_quant.hpp and
// docs/plans/archive/2026-08-09-engine/QUANTIZED_INFERENCE.md section 6.4.
struct QuanChunkHeader {
    uint16_t version;          // QUAN chunk version (1)
    uint16_t num_layers;       // Per-layer entries that follow
    uint32_t positions;        // Calibration positions the scales were chosen on
    uint32_t date;             // YYYYMMDD of the calibration run (0 = unknown)
    uint16_t corpus_length;    // Bytes of corpus name
    uint16_t excluded_length;  // Bytes of excluded-set name
};
static_assert(sizeof(QuanChunkHeader) == 16, "QuanChunkHeader must be 16 bytes");

// One layer's tier and scales. `tier` is QuantTier (src/nn/nn_quant.hpp):
// 0 float, 1 i16f, 2 i8f, 3 i8i, 4 f16.
struct QuanLayerEntry {
    uint8_t  tier;             // QuantTier
    uint8_t  bias_format;      // 0 = float32, 1 = int32 (layer 0 and mode I)
    uint16_t reserved;         // Must be 0
    float    weight_scale;     // q = round(w * weight_scale); 1.0 when the tier carries its own exponent
    float    act_ceiling;      // A_max, mode I only (0 otherwise)
    float    clip_percentile;  // Percentile the clip point was taken at
    float    clip_abs;         // Wmax after clipping
    uint32_t saturated;        // Weights clamped at +-QMAX
};
static_assert(sizeof(QuanLayerEntry) == 24, "QuanLayerEntry must be 24 bytes");

struct EndMarker {
    uint32_t magic;      // "END!" as little-endian uint32
    uint32_t file_size;  // Must match header file_size
};
static_assert(sizeof(EndMarker) == 8, "EndMarker must be 8 bytes");

#pragma pack(pop)

// Helper to calculate checksum size from algorithm
inline size_t checksum_size(ChecksumAlgo algo) {
    switch (algo) {
        case ChecksumAlgo::CRC32:
        case ChecksumAlgo::XXH32:
            return 4;
        case ChecksumAlgo::XXH64:
            return 8;
        case ChecksumAlgo::SHA256:
            return 32;
        default:
            return 0;
    }
}

// Aux feature blocks: fixed-size groups appended at the TAIL of the input
// vector, after opponent borne-off, one bit per block in FeatChunk.aux_blocks.
// A bitmask and not a count, because the blocks are independently present: a
// file carrying only the cube block and a file carrying only the match block
// would be indistinguishable under a count. Tail placement leaves every
// existing feature base unchanged.
constexpr uint8_t AUX_BLOCK_CUBE = 0x01;   // bit 0: cube ownership one-hot + is_cube_action
constexpr uint8_t AUX_BLOCK_MATCH = 0x02;  // bit 1: away-score one-hot, both sides
constexpr uint8_t AUX_BLOCK_KNOWN_MASK = AUX_BLOCK_CUBE | AUX_BLOCK_MATCH;

constexpr uint16_t AUX_BLOCK_CUBE_FEATURES = 4;
constexpr uint16_t AUX_BLOCK_MATCH_FEATURES = 14;

// Minor version a reader needs before it can size a file that sets an aux bit.
constexpr uint16_t MIN_READER_MINOR_AUX_BLOCKS = 2;

// Features contributed by the set aux bits. Bits outside AUX_BLOCK_KNOWN_MASK
// contribute nothing here: their block size is unknown to this reader, which is
// what aux_blocks_known() exists to refuse.
inline uint16_t aux_block_feature_count(uint8_t aux_blocks) {
    uint16_t n = 0;
    if (aux_blocks & AUX_BLOCK_CUBE) n += AUX_BLOCK_CUBE_FEATURES;
    if (aux_blocks & AUX_BLOCK_MATCH) n += AUX_BLOCK_MATCH_FEATURES;
    return n;
}

// True when every set bit names a block this reader knows the size of.
inline bool aux_blocks_known(uint8_t aux_blocks) {
    return (aux_blocks & static_cast<uint8_t>(~AUX_BLOCK_KNOWN_MASK)) == 0;
}

// min_reader_minor a writer must stamp for this bitmask. Zero keeps a file that
// uses no aux block readable by every 1.x reader; a file that uses one must be
// refused by a reader that would mis-size its input vector.
inline uint16_t min_reader_minor_for_aux(uint8_t aux_blocks) {
    return aux_blocks ? MIN_READER_MINOR_AUX_BLOCKS : 0;
}

// The output width every 1.0 to 1.2 reader assumes, FROZEN at 5. It is NOT a
// synonym for NN_OUTPUT_SIZE and must never be re-spelled as one: that is a
// build constant this binary compiles against, and C4b moves it, while this is
// the number already baked into published files and into the readers that read
// them. Keeping the two apart is the whole point of the gate below, which would
// become a tautology the moment they were the same symbol.
constexpr uint16_t LEGACY_OUTPUT_SIZE = 5;

// Minor version a reader needs before it can size a file whose output layer is
// wider than the legacy width.
constexpr uint16_t MIN_READER_MINOR_WIDE_OUTPUT = 3;

// min_reader_minor a writer must stamp for this output count. The test is `>`
// and not `!=` deliberately: models/ genuinely carries networks declaring 1 and
// 3 outputs (scalar-equity networks among them, and two sub-networks of the
// shipped ensembles), every one of which a 1.0 reader loads correctly. Those must keep
// stamping 0, so re-saving one leaves it readable by every older reader; a `!=`
// test would make them unreadable, which is a regression rather than a gate.
inline uint16_t min_reader_minor_for_outputs(uint8_t num_outputs) {
    return num_outputs > LEGACY_OUTPUT_SIZE ? MIN_READER_MINOR_WIDE_OUTPUT : 0;
}

// Minor version a reader needs before it can honour a per-slot output
// activation. Same value as the wide-output gate and named separately on
// purpose: they are two independent reasons a 1.0-1.2 reader would get the
// file wrong, and a later bump may move one without the other.
constexpr uint16_t MIN_READER_MINOR_PER_SLOT_ACT = 3;

// min_reader_minor a writer must stamp for this per-slot linear mask. Zero
// keeps every unmasked file readable by every 1.x reader, which is every file
// shipped today. A non-zero mask MUST be refused by an older reader rather than
// loaded: such a reader knows nothing of NETW.reserved[2], so it would sigmoid
// a slot the writer meant to be linear and return a plausible number in [0,1]
// with no error anywhere.
inline uint16_t min_reader_minor_for_linear_mask(uint8_t linear_mask) {
    return linear_mask ? MIN_READER_MINOR_PER_SLOT_ACT : 0;
}

// A file's min_reader_minor is the strictest its axes demand. Combining them
// here rather than at each writer means a third axis joins in one place.
inline uint16_t min_reader_minor_for(uint8_t aux_blocks, uint8_t num_outputs,
                                     uint8_t linear_mask) {
    const uint16_t a = min_reader_minor_for_aux(aux_blocks);
    const uint16_t o = min_reader_minor_for_outputs(num_outputs);
    const uint16_t m = min_reader_minor_for_linear_mask(linear_mask);
    uint16_t best = a > o ? a : o;
    return best > m ? best : m;
}

// Helper to calculate total features from FeatChunk. Must stay in lockstep with
// nn_encoding_feature_count() (nn_eval.cpp) and FeatureConfig::feature_count()
// (nn_io.hpp): the loader compares NETW.input_size against this one, so any
// disagreement rejects every file.
inline uint16_t calc_feature_count(const FeatChunk& f) {
    // borne_off_zero_explicit is tri-state (0/1/2); values 1 and 2 both add one
    // level-0 slot per player, so clamp with (?1:0), not the raw value.
    uint16_t pip = 24 * 2 * (f.pip_levels + (f.pip_zero_explicit ? 1 : 0));
    uint16_t bar = 2 * (f.bar_levels + (f.bar_zero_explicit ? 1 : 0));
    uint16_t boff = 2 * (f.borne_off_levels + (f.borne_off_zero_explicit ? 1 : 0));
    return pip + bar + boff + aux_block_feature_count(f.aux_blocks);
}

// Helper to get chunk type as a 4-char string (for debugging)
inline void chunk_type_to_string(uint32_t type, char out[5]) {
    out[0] = static_cast<char>(type & 0xFF);
    out[1] = static_cast<char>((type >> 8) & 0xFF);
    out[2] = static_cast<char>((type >> 16) & 0xFF);
    out[3] = static_cast<char>((type >> 24) & 0xFF);
    out[4] = '\0';
}

}  // namespace format
}  // namespace nn
}  // namespace ogx
