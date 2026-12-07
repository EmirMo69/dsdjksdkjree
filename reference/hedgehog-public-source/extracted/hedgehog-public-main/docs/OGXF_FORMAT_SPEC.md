# OGXF Format Specification

## OpenGammon eXtensible Format (OGXF) - Version 1.0

A future-proof, self-describing binary format for neural network models.

> **Public-build note.** This document is shipped with `ogx-public`, which
> supports **ensemble OGXF files only** — every file must contain an
> `ENSR` chunk and one or more `SUBN` sub-network chunks. A single-network
> model is represented as a K=1 ensemble. The legacy `.bin` formats and
> single-network OGXF files (no `ENSR` chunk) are not readable by the
> public engine; `nn_load_ensemble_ogxf` returns `MISSING_CHUNK` for those.
> The chunk descriptions below cover the full format for reference, but the
> public reader/writer only exercises the ensemble path.

---

## Design Principles

1. **Self-describing**: File contains all information needed to interpret its contents
2. **Forward compatible**: Old readers can skip unknown sections (ancillary chunks only)
3. **Backward compatible**: New readers can handle old formats
4. **Chunk-based**: TLV (Type-Length-Value) structure for extensibility
5. **Portable**: Fixed-size types, little-endian byte order, IEEE 754 floats
6. **Secure**: Bounds checking, size limits, cryptographic integrity verification

---

## File Structure Overview

```
┌─────────────────────────────────────────┐
│ File Header (20 bytes)                  │
├─────────────────────────────────────────┤
│ Chunk: NETW - Network Metadata          │  ← Critical (must understand)
├─────────────────────────────────────────┤
│ Chunk: FEAT - Feature Encoding Config   │  ← Critical (must understand)
├─────────────────────────────────────────┤
│ Chunk: LAYR - Layer Definitions         │  ← Critical (must understand)
├─────────────────────────────────────────┤
│ Chunk: WGHT - Weight Data               │  ← Critical (must understand)
├─────────────────────────────────────────┤
│ Chunk: EXPR - Expert Features (optional)│  ← Ancillary (can skip)
├─────────────────────────────────────────┤
│ Chunk: MXOE - MoE Config & Weights(opt)│  ← Critical (if present)
├─────────────────────────────────────────┤
│ Chunk: META - Training Metadata (opt)   │  ← Ancillary (can skip)
├─────────────────────────────────────────┤
│ Chunk: ENSR - Ensemble Router           │  ← Critical (required in public build)
├─────────────────────────────────────────┤
│ Chunk: SUBN - Sub-Network 0             │  ← Critical (required in public build)
├─────────────────────────────────────────┤
│ Chunk: SUBN - Sub-Network 1 (if K>=2)   │  ← Critical
├─────────────────────────────────────────┤
│ ...additional SUBN chunks...            │
├─────────────────────────────────────────┤
│ Chunk: SIGN - Digital Signature (opt)   │  ← Ancillary (can skip)
├─────────────────────────────────────────┤
│ Chunk: CSUM - Checksum                  │  ← Critical (must verify)
├─────────────────────────────────────────┤
│ End Marker (8 bytes)                    │
└─────────────────────────────────────────┘
```

### Chunk Ordering

Required chunk order:
1. File Header (always first)
2. NETW (must be first chunk; describes the ensemble's primary architecture)
3. FEAT (must come before WGHT)
4. LAYR (must come before WGHT)
5. WGHT (base/primary network weights)
6. Optional chunks (EXPR, MXOE, META) in any order
7. ENSR (required in public build — must precede SUBN chunks)
8. SUBN chunks (one per sub-network, in order by network_index)
9. SIGN (if present, must be second-to-last chunk)
10. CSUM (must be last chunk before end marker)
11. End Marker (always last)

Readers MAY reject files that violate this ordering.

---

## File Header (20 bytes)

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | char[4]  | Magic: `"OGXF"` (0x4F475846 little-endian) |
| 4      | 2    | uint16   | Format version major (1) |
| 6      | 2    | uint16   | Format version minor (0) |
| 8      | 2    | uint16   | Minimum reader version major |
| 10     | 2    | uint16   | Minimum reader version minor |
| 12     | 4    | uint32   | Total file size in bytes |
| 16     | 4    | uint32   | Flags (see below) |

**Version semantics:**
- Major version change = breaking format change
- Minor version change = backward-compatible additions
- Minimum reader version: Readers with version < min MUST reject the file

**Header flags:**

| Bit | Name | Description |
|-----|------|-------------|
| 0   | HAS_SIGNATURE | File contains SIGN chunk |
| 1   | HAS_EXPERT_FEATURES | File contains EXPR chunk |
| 3   | HAS_ENSEMBLE | File contains ENSR + SUBN chunks. Always set in public-build files. |
| 2,4-31 | Reserved | Must be 0 |

**Endianness validation:**
The magic bytes `"OGXF"` also serve as an endianness check. On little-endian systems, reading the magic as uint32 yields 0x4658474F. If a reader sees 0x4F475846, the file was written on a big-endian system and cannot be read without byte-swapping (which is not supported).

**Security limits:**
- Maximum file size: 100 MB (0x6400000 bytes)
- Readers MUST reject files larger than this limit
- Readers MUST verify file_size matches actual file size on disk

---

## Chunk Structure

Each chunk follows this structure:

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | char[4]  | Chunk type (4-character code) |
| 4      | 4    | uint32   | Chunk data length (excludes 12-byte header) |
| 8      | 2    | uint16   | Chunk flags (see below) |
| 10     | 2    | uint16   | Reserved (must be 0) |
| 12     | N    | byte[]   | Chunk data |

**Chunk flags:**

| Bit | Name | Description |
|-----|------|-------------|
| 0   | CRITICAL | Reader MUST understand this chunk or reject the file |
| 1   | SAFE_TO_COPY | Chunk can be preserved when editing (for tools) |
| 2-15 | Reserved | Must be 0 |

**Critical vs Ancillary chunks:**
- **Critical chunks** (flag bit 0 set): Reader MUST understand the chunk type to use the file correctly. If a reader encounters an unknown critical chunk, it MUST reject the file.
- **Ancillary chunks** (flag bit 0 clear): Reader can safely skip unknown ancillary chunks.

**Standard chunk criticality:**

| Chunk | Critical | Description |
|-------|----------|-------------|
| NETW  | Yes      | Network architecture - required |
| FEAT  | Yes      | Feature encoding - required for correct evaluation |
| LAYR  | Yes      | Layer definitions - required |
| WGHT  | Yes      | Weight data - required |
| EXPR  | No       | Expert features - optional enhancement |
| META  | No       | Metadata - informational only |
| ENSR  | Yes      | Ensemble router - required in public-build files |
| SUBN  | Yes      | Sub-network - required in public-build files |
| SIGN  | No       | Signature - optional verification |
| CSUM  | Yes      | Checksum - required for integrity |

**Chunk type naming convention:**

Chunk types are 4 ASCII bytes stored as uint32 in little-endian order.
```
Example: "NETW" = 'N' + ('E'<<8) + ('T'<<16) + ('W'<<24) = 0x5754454E
```

**Security limits:**
- Maximum chunk data length: 50 MB (0x3200000 bytes)
- Maximum number of chunks: 100
- Readers MUST validate chunk length before reading
- Readers MUST verify chunk data does not extend past file end

### Chunk Alignment

Chunks are NOT padded. Next chunk starts immediately after previous chunk data.

---

## Required Chunks

### NETW - Network Metadata

Describes the overall network architecture and encoding.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 1    | uint8    | Encoding type (see table below) |
| 1      | 1    | uint8    | Number of layers (including output) |
| 2      | 1    | uint8    | Activation function for hidden layers |
| 3      | 1    | uint8    | Output activation function |
| 4      | 2    | uint16   | Input feature count |
| 6      | 2    | uint16   | Output size (always 5 for backgammon) |
| 8      | 4    | uint32   | Total parameter count |
| 12     | 4    | uint32   | Reserved (must be 0) |

**Encoding types:**

| Value | Name | Features | Description |
|-------|------|----------|-------------|
| 0     | N_HOT | 430 | Cumulative: N checkers activates levels 1..N |
| 1     | ONE_HOT | 432 | Exclusive: N checkers activates only level N |
| 2     | ONE_HOT_IMPLICIT_ZERO | 430 | 1-hot but level 0 is implicit everywhere |
| 3     | N_HOT_EXPLICIT_ZERO | 432 | N-hot but level 0 is explicit everywhere |
| 4-255 | Reserved | - | Future encodings |

**Activation functions:**

| Value | Name | Formula |
|-------|------|---------|
| 0     | CLIPPED_RELU | max(0, min(x, 6)) |
| 1     | RELU | max(0, x) |
| 2     | SIGMOID | 1 / (1 + exp(-x)) |
| 3     | TANH | tanh(x) |
| 4     | LINEAR | x |
| 5     | LEAKY_RELU | x if x > 0 else 0.01x |
| 6-255 | Reserved | Future activations |

---

### FEAT - Feature Encoding Configuration

Describes how board positions are encoded into input features. This chunk fully specifies the feature layout, enabling experimentation with different encodings.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 1    | uint8    | Encoding style (0=N-hot, 1=1-hot) |
| 1      | 1    | uint8    | Pip levels: checker counts distinguished per point (1-15) |
| 2      | 1    | uint8    | Bar levels: checker counts distinguished on bar (1-15) |
| 3      | 1    | uint8    | Borne-off levels: counts distinguished for borne-off (1-16) |
| 4      | 1    | uint8    | Pip zero explicit: 1 if level-0 feature for empty points |
| 5      | 1    | uint8    | Bar zero explicit: 1 if level-0 feature for empty bar |
| 6      | 1    | uint8    | Borne-off zero explicit: 1 if level-0 feature for 0 borne-off |
| 7      | 1    | uint8    | Reserved (must be 0) |

**Feature count calculation:**

```
pip_features = 24 × 2 × (pip_levels + pip_zero_explicit)
bar_features = 2 × (bar_levels + bar_zero_explicit)
borne_off_features = 2 × (borne_off_levels + borne_off_zero_explicit)
total_features = pip_features + bar_features + borne_off_features
```

**Current default configurations:**

| Config | Style | Pip | Bar | B-Off | Pip 0 | Bar 0 | B-Off 0 | Total |
|--------|-------|-----|-----|-------|-------|-------|---------|-------|
| N-hot (current) | 0 | 8 | 8 | 15 | 0 | 0 | 0 | 430 |
| 1-hot (current) | 1 | 8 | 8 | 15 | 0 | 0 | 1 | 432 |
| Reduced (6-level) | 1 | 6 | 6 | 15 | 0 | 0 | 1 | 336 |
| Full explicit | 1 | 8 | 8 | 15 | 1 | 1 | 1 | 482 |

**Feature layout (in order):**

1. Opponent pip features: `24 × (pip_levels + pip_zero_explicit)`
2. Our pip features: `24 × (pip_levels + pip_zero_explicit)`
3. Our bar features: `bar_levels + bar_zero_explicit`
4. Opponent bar features: `bar_levels + bar_zero_explicit`
5. Our borne-off features: `borne_off_levels + borne_off_zero_explicit`
6. Opponent borne-off features: `borne_off_levels + borne_off_zero_explicit`

**Encoding style semantics:**

| Style | N checkers activates | Use case |
|-------|---------------------|----------|
| N-hot (0) | Levels 1, 2, ..., N | Efficient incremental updates |
| 1-hot (1) | Only level N | No inductive bias |

**Example: 6-level 1-hot encoding**

With `pip_levels=6, bar_levels=6, borne_off_levels=15, borne_off_zero_explicit=1`:
- Points with 1-5 checkers: distinct features
- Points with 6+ checkers: same feature (level 6)
- Total: 24×2×6 + 2×6 + 2×16 = 288 + 12 + 32 = 332 features

This reduces input size by 23% while preserving most information (6+ checkers on one point is rare).

---

### LAYR - Layer Definitions

Describes each layer's dimensions. Layers are numbered 0 to N-1, where layer N-1 is the output layer.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 1    | uint8    | Number of layer entries |
| 1      | 1    | uint8    | Reserved (must be 0) |
| 2      | 2    | uint16   | Reserved (must be 0) |
| 4+i*8  | 8    | LayerDef | Layer definition i |

**LayerDef structure (8 bytes):**

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 2    | uint16   | Input size (neurons from previous layer or input features) |
| 2      | 2    | uint16   | Output size (neurons in this layer) |
| 4      | 1    | uint8    | Layer type (see below) |
| 5      | 1    | uint8    | Activation function (0xFF = use default from NETW) |
| 6      | 2    | uint16   | Flags (reserved, must be 0) |

**Layer types:**

| Value | Name | Description |
|-------|------|-------------|
| 0     | DENSE | Fully connected layer |
| 1     | SPARSE | Sparse input (for NNUE first layer) |
| 2-255 | Reserved | Future layer types |

**Example for 432→2048→512→5 network:**
```
Layer 0: input=432,  output=2048, type=SPARSE (input layer)
Layer 1: input=2048, output=512,  type=DENSE  (hidden layer)
Layer 2: input=512,  output=5,    type=DENSE  (output layer)
```

---

### WGHT - Weight Data

Contains all weight matrices, stored consecutively by layer.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | uint32   | Weight data format (0 = float32) |
| 4      | 4    | uint32   | Total weight count |
| 8      | 4    | float32  | Float sentinel (must be 1.0f = 0x3F800000) |
| 12     | N*4  | float[]  | Weight values |

**Float sentinel:** The sentinel value 1.0f verifies IEEE 754 float format compatibility. Readers MUST reject files where the sentinel does not equal 1.0f exactly.

**Weight storage order:**
- Layers in order (0 to N-1)
- Within each layer: weights then biases
- **Layer 0 (sparse input):** Weights stored as `weights[input_idx][output_idx]` for efficient feature-major accumulation
- **Layer 1+ (dense):** Weights stored as `weights[output_idx][input_idx]` for efficient output-major SIMD
- Biases: `biases[output_idx]`

**Weight data formats:**

| Value | Name | Size | Description |
|-------|------|------|-------------|
| 0     | FLOAT32 | 4 bytes | IEEE 754 single precision |
| 1     | FLOAT16 | 2 bytes | IEEE 754 half precision |
| 2     | BFLOAT16 | 2 bytes | Brain floating point |
| 3     | INT8_QUANTIZED | 1 byte | Quantized with scale factor |
| 4-255 | Reserved | - | Future formats |

For quantized formats, additional metadata is stored before weights:
```
[Quantization header for INT8_QUANTIZED]
  4 bytes: float32 scale factor
  4 bytes: float32 zero point
```

**Weight validation:**
Readers MUST validate all weight values:
- Reject weights containing NaN (not-a-number)
- Reject weights containing Inf (positive or negative infinity)
- Reject weights with absolute value > 1e6 (unreasonable magnitude)
- Optionally warn on denormalized floats (performance impact)

Weight validation prevents:
- Silent incorrect evaluation from corrupted weights
- Denial-of-service from crafted adversarial weights
- Propagation of training failures

---

## Optional Chunks

### EXPR - Expert Features

Describes hand-crafted expert features that supplement learned features.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 2    | uint16   | Number of expert features |
| 2      | 2    | uint16   | Expert hidden layer size (0 = direct to output) |
| 4      | 2*N  | uint16[] | Feature IDs (N = number of features) |
| 4+2*N  | M    | float[]  | Expert weights (if hidden > 0) |
| ...    | ...  | float[]  | Expert biases |
| ...    | ...  | float[]  | Expert-to-hidden2 weights |

**Feature IDs (16-bit):**

| ID | Name | Description | Normalization |
|----|------|-------------|---------------|
| 0x0001 | PIP_COUNT_US | Our pip count | / 375.0 |
| 0x0002 | PIP_COUNT_OPP | Opponent pip count | / 375.0 |
| 0x0003 | BLOT_COUNT_US | Our exposed blots | / 15.0 |
| 0x0004 | BLOT_COUNT_OPP | Opponent exposed blots | / 15.0 |
| 0x0005 | PRIME_LENGTH_US | Longest prime (consecutive blocked points) | / 6.0 |
| 0x0006 | PRIME_LENGTH_OPP | Opponent's longest prime | / 6.0 |
| 0x0007 | ANCHOR_COUNT_US | Points in opponent's home with 2+ checkers | / 6.0 |
| 0x0008 | ANCHOR_COUNT_OPP | Opponent's anchors in our home | / 6.0 |
| 0x0009 | CONTACT | 1 if contact position, 0 if pure race | boolean |
| 0x000A | RACE_LEADER | 1 if we're ahead in race, 0 otherwise | boolean |
| 0x000B | BUILDERS_US | Spare checkers that can make points | / 10.0 |
| 0x000C | BUILDERS_OPP | Opponent's builders | / 10.0 |
| 0x000D | HOME_BOARD_POINTS_US | Points made in our home board | / 6.0 |
| 0x000E | HOME_BOARD_POINTS_OPP | Opponent's home board points | / 6.0 |
| 0x000F | TIMING_US | Timing/wastage metric | normalized |
| 0x0010 | TIMING_OPP | Opponent's timing | normalized |
| 0x0100-0x01FF | Reserved | Phase 2 features | - |
| 0x0200-0x0FFF | Reserved | Future features | - |
| 0xF000-0xFFFE | User-defined | Custom features | user-defined |
| 0xFFFF | Invalid | Sentinel value | - |

**Weight storage for expert network:**
1. Expert input → expert hidden: `[num_features][expert_hidden_size]`
2. Expert hidden biases: `[expert_hidden_size]`
3. Expert hidden → hidden2: `[hidden2_size][expert_hidden_size]`

---

### MXOE - Mixture of Experts (Critical)

Configuration and weights for K≥2 expert heads. Present only when the network uses MoE.

**Header (32 bytes):**

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 1    | uint8    | num_experts (K, 2-4) |
| 1      | 1    | uint8    | top_k (training) |
| 2      | 1    | uint8    | inference_top_k (0 = same as top_k) |
| 3      | 1    | uint8    | straight_through (1 = STE enabled) |
| 4      | 2    | uint16   | h1_size |
| 6      | 2    | uint16   | h2_size (per-head hidden dim) |
| 8      | 2    | uint16   | expert_hidden_size |
| 10     | 2    | uint16   | gate_hidden_size (0 = direct linear) |
| 12     | 2    | uint16   | num_gate_features |
| 14     | 2    | uint16   | router_mode (0=learned, 1=hardcoded) |
| 16     | 4    | float    | gate_temperature |
| 20     | 4    | float    | load_balance_lambda |
| 24     | 4    | float    | auxiliary_lambda |
| 28     | 4    | float    | selection_lambda |

**Followed by (all float32):**

1. **Gate weights** (when gate_hidden_size == 0):
   - `gate_weights[K][num_gate_features]`
   - `gate_biases[K]`

   **Gate weights** (when gate_hidden_size > 0):
   - `gate_h1_weights[gate_hidden][num_gate_features]`
   - `gate_h1_biases[gate_hidden]`
   - `gate_out_weights[K][gate_hidden]`
   - `gate_out_biases[K]`

2. **Per-expert head weights** (for each k in 0..K-1):
   - `h1_weights[k][h2_size][h1_size]`
   - `head_biases[k][h2_size]`
   - `expert_weights[k][h2_size][expert_hidden_size]`
   - `output_weights[k][5][h2_size]`
   - `output_biases[k][5]`

3. **Routing rules** (only when router_mode == 1):

   | Offset | Size | Type   | Description |
   |--------|------|--------|-------------|
   | 0      | 1    | uint8  | default_expert |
   | 1      | 1    | uint8  | num_rules |
   | 2      | 2    | -      | Reserved |

   Per rule:

   | Offset | Size | Type   | Description |
   |--------|------|--------|-------------|
   | 0      | 1    | uint8  | expert (target) |
   | 1      | 1    | uint8  | num_conditions |
   | 2      | 2    | -      | Reserved |

   Per condition:

   | Offset | Size | Type   | Description |
   |--------|------|--------|-------------|
   | 0      | 2    | uint16 | feature_id (from EXPR/ROUT) |
   | 2      | 1    | uint8  | op (0=LT, 1=GT, 2=LE, 3=GE, 4=EQ) |
   | 3      | 1    | -      | Reserved |
   | 4      | 4    | float  | threshold (normalized) |

**Backward compatibility:** Files written before routing rules have `router_mode=0` and no trailing routing data. Readers should check `router_mode` and only parse routing rules when `router_mode == 1`.

---

### META - Training Metadata

Optional provenance information for reproducibility.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | uint32   | Number of key-value pairs |
| 4      | ...  | Entry[]  | Key-value entries |

**Entry structure:**
```
2 bytes: key length (K)
K bytes: key string (UTF-8, no null terminator)
2 bytes: value length (V)
V bytes: value string (UTF-8, no null terminator)
```

**Standard keys:**

| Key | Description | Example |
|-----|-------------|---------|
| `trainer_version` | Training software version | `"1.2.3"` |
| `training_games` | Number of games trained | `"1000000"` |
| `training_date` | ISO 8601 date | `"2024-01-15T10:30:00Z"` |
| `config_file` | Training config used | `"configs/production.json"` |
| `optimizer` | Optimizer type | `"adamw"` |
| `learning_rate` | Final learning rate | `"0.0001"` |
| `base_model` | Parent model if resumed | `"models/v1/final.ogxf"` |
| `error_rate` | Measured ER (mEMG) | `"12.5"` |
| `git_commit` | Source code version | `"abc123"` |

---

### ENSR - Ensemble Router (Critical)

Configuration for multi-network ensemble routing. Present only when the file contains an ensemble (`HAS_ENSEMBLE` flag set). Defines the router that selects which sub-network evaluates each position.

**Chunk type code:** `0x52534E45` ("ENSR")

**EnsrChunkHeader (8 bytes):**

| Offset | Size | Type    | Description |
|--------|------|---------|-------------|
| 0      | 1    | uint8   | Number of sub-networks (1-8) |
| 1      | 1    | uint8   | Default network index (fallback when no rule matches) |
| 2      | 1    | uint8   | Number of routing rules (0-16) |
| 3      | 1    | uint8   | Number of router features |
| 4      | 4    | uint8[4]| Reserved (must be 0) |

**Following the header:**

1. **Router feature IDs** (`num_router_features` × `uint16`): Feature IDs from the expert feature registry used as router inputs.

2. **Routing rules** (same binary format as MXOE hardcoded routing):
   - Each rule: `uint8 expert` (network index), `uint8 num_conditions`, then per-condition: `uint16 feature_id`, `uint8 op`, `float threshold`
   - Operations: 0=LT, 1=GT, 2=LE, 3=GE, 4=EQ
   - Rules are evaluated in order; first match wins

**Relationship to SUBN:** The ENSR chunk MUST precede all SUBN chunks. The `num_networks` field must match the number of SUBN chunks.

---

### SUBN - Sub-Network (Critical)

Contains a complete embedded sub-network for an ensemble. One SUBN chunk per sub-network, ordered by `network_index`.

**Chunk type code:** `0x4E425553` ("SUBN")

**SubnChunkHeader (8 bytes):**

| Offset | Size | Type    | Description |
|--------|------|---------|-------------|
| 0      | 1    | uint8   | Network index (0-based) |
| 1      | 1    | uint8   | Name length in bytes |
| 2      | 6    | uint8[6]| Reserved (must be 0) |

**Following the header:**

1. **Name string** (`name_length` bytes, UTF-8): Human-readable label for this sub-network (e.g., "contact", "race").

2. **Embedded network chunks**: A sequence of standard network chunks (NETW, FEAT, LAYR, WGHT, and optionally EXPR, ROUT, MXOE) that fully define the sub-network. These use the same formats as top-level chunks but are nested within the SUBN data.

**Notes:**
- Each sub-network is independent and may have different architectures (hidden sizes, MoE config, feature encoding)
- Sub-networks share endgame tables at the evaluation layer (not stored in the file)
- The ENSR chunk's routing rules reference sub-networks by their `network_index`

---

### SIGN - Digital Signature (Optional)

Optional cryptographic signature for model authenticity and tamper detection. This is an **ancillary chunk** - readers that don't support signatures can skip it.

The signature covers the SHA-256 hash of all bytes from file header start to SIGN chunk header (exclusive). This is the same coverage as CSUM but uses the SHA-256 hash regardless of the CSUM algorithm.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | uint32   | Signature algorithm |
| 4      | 2    | uint16   | Key ID length (K) |
| 6      | K    | char[]   | Key identifier (UTF-8, e.g., fingerprint or name) |
| 6+K    | 2    | uint16   | Signature length (S) |
| 8+K    | S    | byte[]   | Signature data |

**Signature algorithms:**

| Value | Name | Signature Size | Description |
|-------|------|----------------|-------------|
| 0     | ED25519 | 64 bytes | Ed25519 (recommended) |
| 1     | ECDSA_P256 | 64 bytes | ECDSA with P-256 curve |
| 2     | RSA_PSS_2048 | 256 bytes | RSA-PSS with 2048-bit key |
| 3-255 | Reserved | - | Future algorithms |

**Key identifier:**
The key ID helps identify which public key to use for verification. Common formats:
- Hex fingerprint: `"SHA256:abc123..."`
- Key name: `"my-signing-key-2026"`
- Empty string: Single known key (e.g., embedded in reader)

**Use cases:**
1. **Model distribution:** Verify model authenticity when downloading from the internet
2. **Pipeline integration:** Gate downstream consumers on a signature from a trusted publisher
3. **Audit:** Record which key signed a model alongside training metadata

**Signature verification:**
1. Compute SHA-256 hash of bytes [0, SIGN_chunk_offset)
2. Verify signature over the hash using the public key
3. If verification fails, readers MAY:
   - Reject the file (recommended for untrusted sources)
   - Warn and continue (for local/trusted files)
   - Log the failure for auditing

**Recommendations:**
- Use Ed25519 (algorithm 0) - fast, secure, small signatures
- Include meaningful key IDs for key management
- Verify signatures when consuming models from untrusted sources

---

### CSUM - Checksum

File integrity verification. This is a **critical chunk** - readers MUST verify the checksum.

**Checksum coverage:** All bytes from file header start (offset 0) to the CSUM chunk header (exclusive). This includes the file header, all preceding chunks (headers and data), but excludes the CSUM chunk itself and the end marker.

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | uint32   | Checksum algorithm |
| 4      | N    | byte[]   | Checksum value (size depends on algorithm) |

**Checksum algorithms:**

| Value | Name | Size | Description |
|-------|------|------|-------------|
| 0     | CRC32 | 4 bytes | CRC-32 (ISO 3309, polynomial 0x04C11DB7) |
| 1     | XXH32 | 4 bytes | xxHash 32-bit |
| 2     | XXH64 | 8 bytes | xxHash 64-bit |
| 3     | SHA256 | 32 bytes | SHA-256 cryptographic hash (recommended) |
| 4-255 | Reserved | - | Future algorithms |

**Recommendations:**
- Use SHA256 (algorithm 3) for new files - provides cryptographic integrity
- CRC32 is acceptable for local use but can be forged by attackers
- Readers MUST support at least CRC32 and SHA256
- Writers SHOULD use SHA256 for files distributed over networks

**Checksum verification failure:**
If checksum verification fails, readers MUST:
1. Reject the file entirely
2. Report the expected and actual checksum values
3. NOT attempt to use the weights

---

## End Marker (8 bytes)

| Offset | Size | Type     | Description |
|--------|------|----------|-------------|
| 0      | 4    | char[4]  | End magic: `"END!"` (0x21444E45 little-endian) |
| 4      | 4    | uint32   | File size (must match header) |

**File size validation:**
Readers MUST verify that all three file size values match:
1. `file_size` in the file header (offset 12)
2. `file_size` in the end marker (offset file_size - 4)
3. Actual file size on disk

If any of these values differ, the file is corrupt and MUST be rejected.

This triple-validation prevents:
- Truncated files from being loaded
- Appended garbage data from being processed
- Header/trailer tampering attacks

---

## Reading Algorithm

```
1. Verify actual file size on disk <= 100 MB (security limit)
2. Read file header (20 bytes)
   a. Verify magic "OGXF"
   b. Verify endianness (magic as uint32 should be 0x4658474F on LE systems)
   c. Check version - if reader_version < min_reader_version, fail
   d. Check version - if major > supported, fail
   e. Verify header.file_size matches actual file size
3. Initialize chunk count = 0
4. While not at end marker:
   a. If chunk_count >= 100, fail (too many chunks)
   b. Read chunk header (12 bytes: type, length, flags, reserved)
   c. Verify chunk length <= 50 MB and doesn't extend past file end
   d. If CRITICAL flag set and chunk type unknown, FAIL
   e. If chunk type known:
      - Parse chunk data
      - Validate chunk-specific constraints
   f. If chunk type unknown and not CRITICAL:
      - Skip (seek forward by length)
      - Log warning if desired
   g. chunk_count++
5. Verify end marker magic "END!"
6. Verify end_marker.file_size == header.file_size
7. Verify CSUM chunk was present (required)
8. Verify checksum matches computed value
9. If SIGN chunk present and verification is enabled:
   a. Verify signature
   b. On failure: reject or warn based on trust policy
10. Validate cross-chunk consistency:
    - NETW.input_size == FEAT calculated feature count
    - Layer definitions match NETW metadata
    - Weight count matches layer definitions
    - WGHT.float_sentinel == 1.0f
    - All weights are finite (not NaN or Inf)
    - All weights have reasonable magnitude (|w| <= 1e6)
    - Expert feature count matches EXPR header (if present)
```

---

## Writing Algorithm

```
1. Validate all weights are finite and reasonable before writing
2. Write file header (20 bytes):
   - Magic "OGXF"
   - Version major=1, minor=0
   - min_reader_major=1, min_reader_minor=0
   - file_size=0 (placeholder)
   - flags (set HAS_SIGNATURE if signing, HAS_EXPERT_FEATURES if EXPR present)
3. Write NETW chunk (flags: CRITICAL=1)
4. Write FEAT chunk (flags: CRITICAL=1)
5. Write LAYR chunk (flags: CRITICAL=1)
6. Write WGHT chunk (flags: CRITICAL=1)
   - Include float_sentinel = 1.0f
7. If expert features enabled, write EXPR chunk (flags: CRITICAL=0)
8. If metadata present, write META chunk (flags: CRITICAL=0)
9. If signing:
   a. Compute SHA-256 of bytes [0, current_position)
   b. Sign the hash
   c. Write SIGN chunk (flags: CRITICAL=0)
10. Compute checksum (SHA-256 recommended) of bytes [0, current_position)
11. Write CSUM chunk (flags: CRITICAL=1)
12. Write end marker with current file size
13. Seek back to header, update file_size field
```

---

## Example: K=1 Ensemble, Small Network (80 neurons)

```
File: 432→80→5 network wrapped as a single-member ensemble, 1-hot encoding,
      no expert features.

Header:         20 bytes
NETW chunk:     12 + 16 = 28 bytes (primary network architecture)
FEAT chunk:     12 + 8 = 20 bytes
LAYR chunk:     12 + 4 + 16 = 32 bytes (2 layers × 8 bytes each)
WGHT chunk:     12 + 12 + (432*80 + 80 + 80*5 + 5)*4 = 140,784 bytes
ENSR chunk:     ~64 bytes (router config: no rules, default_network=0)
SUBN chunk:     ~140,800 bytes (one sub-network = the primary network)
CSUM chunk:     12 + 36 = 48 bytes (SHA-256)
End marker:     8 bytes

Total: ~282 KB
```

---

## Example: K=2 Ensemble (contact + no_contact subnets)

```
Two 432→100→5 sub-networks routed on a single binary feature (contact).
1-hot encoding, no expert features.

Header:         20 bytes
NETW chunk:     28 bytes (primary architecture)
FEAT chunk:     20 bytes
LAYR chunk:     32 bytes (2 layers)
WGHT chunk:     12 + 12 + (432*100 + 100 + 100*5 + 5)*4 = 174,484 bytes
ENSR chunk:     ~96 bytes (1 routing rule on "contact" feature)
SUBN chunk 0:   ~174,500 bytes (no-contact subnet)
SUBN chunk 1:   ~174,500 bytes (contact subnet)
CSUM chunk:     48 bytes (SHA-256)
End marker:     8 bytes

Total: ~525 KB
```

---

## Forward Compatibility

Readers MUST:
1. Check the CRITICAL flag on unknown chunks
2. Skip unknown **ancillary** chunks (CRITICAL=0), log warning if desired
3. **Reject** files with unknown **critical** chunks (CRITICAL=1)
4. Ignore unknown bits in flags fields
5. Handle larger-than-expected chunk data sizes (use only expected fields, skip remainder)

Readers MUST NOT:
1. Fail on unknown ancillary chunks
2. Use models where FEAT chunk indicates incompatible encoding
3. Assume chunk order (except NETW must come first, CSUM must come last)
4. Skip checksum verification
5. Accept files where any of the three file_size values differ

---

## File Extension

- `.ogxf` — OGXF format files (ensemble OGXF only in the public build)

---

## Security Considerations

### Untrusted File Handling

OGXF files may be received from untrusted sources (internet downloads, distributed training, user uploads). Readers MUST implement defensive parsing:

**Size Limits:**
- Maximum file size: 100 MB
- Maximum chunk size: 50 MB
- Maximum chunks: 100
- Maximum layers: 16
- Maximum layer size: 4096 neurons

**Input Validation:**
- Validate all offsets before seeking
- Check chunk length doesn't extend past file end
- Reject overlapping chunks
- Use bounded memory allocation based on declared sizes

**Weight Validation:**
- Reject NaN and Inf values
- Reject weights with |value| > 1e6
- Consider flushing denormalized floats to zero (performance)

**Integer Overflow Prevention:**
- Use checked arithmetic for size calculations
- Validate layer size products don't overflow
- Verify weight counts match layer dimensions

### Integrity Verification

**Checksum (CSUM):**
- CRC32: Fast but not cryptographically secure (can be forged)
- SHA-256: Cryptographically secure, recommended for distributed files
- Readers MUST verify checksum before using weights

**Signature (SIGN):**
- Ed25519: Fast, secure, recommended
- Provides authenticity (who created the file) and integrity
- Use for models from external sources

### Attack Vectors Defended

| Attack | Defense |
|--------|---------|
| Buffer overflow | Chunk length validation, size limits |
| Integer overflow | Checked arithmetic, layer size limits |
| Zip bomb (if compression added) | Uncompressed size limits |
| NaN/Inf injection | Weight validation |
| Denormal float DoS | Optional flush to zero |
| Forged checksum | SHA-256 (CRC32 is forgeable) |
| Model tampering | SIGN chunk verification |
| Truncated file | Triple file size validation |

---

## Version History

| Version | Date | Changes |
|---------|------|---------|
| 1.0 | 2024-01 | Initial specification |
| 1.0 | 2025-01 | Security hardening: SHA-256 checksum, SIGN chunk, chunk flags (critical/ancillary), size limits, weight validation, file size triple-validation, min_reader_version in header |

