// The quantization descriptor, and the bytes it describes. See nn_quant.hpp.

#include "nn_quant.hpp"
#include "nn_format.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace ogx {
namespace nn {

namespace {

char g_error[256] = "";

void set_error(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void set_error(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_error, sizeof(g_error), fmt, ap);
    va_end(ap);
}

// Append raw bytes of a trivially copyable value.
template <typename T>
void put(std::vector<uint8_t>* out, const T& v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
    out->insert(out->end(), p, p + sizeof(T));
}

// The bias vector of a layer is int32 for the sparse input layer and for a
// mode-I hidden layer, and float everywhere else. One rule, asked in both
// directions, so the writer and the reader cannot disagree about a width.
bool layer_bias_is_int32(const QuantLayer& ly, size_t index) {
    return index == 0 || quant_tier_is_integer_mode(ly.tier);
}

}  // namespace

const char* quant_tier_name(QuantTier t) {
    switch (t) {
        case QuantTier::I16F: return "i16f";
        case QuantTier::I8F:  return "i8f";
        case QuantTier::I8I:  return "i8i";
        case QuantTier::F16:  return "f16";
        case QuantTier::FLOAT: break;
    }
    return "fp32";
}

QuantTier quant_tier_from_name(const char* s) {
    if (!s) return QuantTier::FLOAT;
    if (!strcmp(s, "i16f")) return QuantTier::I16F;
    if (!strcmp(s, "i8f"))  return QuantTier::I8F;
    if (!strcmp(s, "i8i"))  return QuantTier::I8I;
    if (!strcmp(s, "f16"))  return QuantTier::F16;
    return QuantTier::FLOAT;
}

size_t quant_tier_width(QuantTier t) {
    switch (t) {
        case QuantTier::I16F:
        case QuantTier::F16:  return 2;
        case QuantTier::I8F:
        case QuantTier::I8I:  return 1;
        case QuantTier::FLOAT: break;
    }
    return 4;
}

bool quant_model_is_empty(const QuantModel& q) {
    for (const QuantLayer& ly : q.layers)
        if (ly.tier != QuantTier::FLOAT) return false;
    return true;
}

// --- QUAN chunk body ---------------------------------------------------------

std::vector<uint8_t> quan_chunk_serialize(const QuantModel& q) {
    std::vector<uint8_t> out;
    format::QuanChunkHeader hdr = {
        q.version,
        static_cast<uint16_t>(q.layers.size()),
        q.positions,
        q.date,
        static_cast<uint16_t>(q.corpus.size()),
        static_cast<uint16_t>(q.excluded.size())
    };
    put(&out, hdr);
    for (size_t i = 0; i < q.layers.size(); i++) {
        const QuantLayer& ly = q.layers[i];
        format::QuanLayerEntry e = {
            static_cast<uint8_t>(ly.tier),
            static_cast<uint8_t>(layer_bias_is_int32(ly, i) ? 1 : 0),
            0,
            ly.weight_scale,
            ly.act_ceiling,
            ly.clip_percentile,
            ly.clip_abs,
            ly.saturated
        };
        put(&out, e);
    }
    out.insert(out.end(), q.corpus.begin(), q.corpus.end());
    out.insert(out.end(), q.excluded.begin(), q.excluded.end());
    return out;
}

bool quan_chunk_parse(const uint8_t* data, size_t length, QuantModel* out) {
    if (!data || !out) return false;
    if (length < sizeof(format::QuanChunkHeader)) {
        set_error("QUAN chunk is %zu bytes, shorter than its header", length);
        return false;
    }
    format::QuanChunkHeader hdr;
    memcpy(&hdr, data, sizeof(hdr));
    if (hdr.version != 1) {
        set_error("QUAN chunk version %u is not 1", (unsigned)hdr.version);
        return false;
    }
    const size_t entries_bytes = (size_t)hdr.num_layers * sizeof(format::QuanLayerEntry);
    const size_t want = sizeof(hdr) + entries_bytes + hdr.corpus_length + hdr.excluded_length;
    if (length != want) {
        set_error("QUAN chunk is %zu bytes, expected %zu for %u layers", length, want,
                  (unsigned)hdr.num_layers);
        return false;
    }

    out->version = hdr.version;
    out->positions = hdr.positions;
    out->date = hdr.date;
    out->layers.assign(hdr.num_layers, QuantLayer{});
    const uint8_t* p = data + sizeof(hdr);
    for (uint16_t i = 0; i < hdr.num_layers; i++) {
        format::QuanLayerEntry e;
        memcpy(&e, p, sizeof(e));
        p += sizeof(e);
        if (e.tier > static_cast<uint8_t>(QuantTier::F16)) {
            set_error("QUAN layer %u names tier %u, which does not exist", (unsigned)i, (unsigned)e.tier);
            return false;
        }
        QuantLayer& ly = out->layers[i];
        ly.tier = static_cast<QuantTier>(e.tier);
        ly.weight_scale = e.weight_scale;
        ly.act_ceiling = e.act_ceiling;
        ly.clip_percentile = e.clip_percentile;
        ly.clip_abs = e.clip_abs;
        ly.saturated = e.saturated;
        // The bias width is derivable from (index, tier), so a file whose
        // stored flag disagrees is a file built by something that does not
        // share this rule. Refuse it rather than reading at the other width.
        const bool want_i32 = layer_bias_is_int32(ly, i);
        if ((e.bias_format != 0) != want_i32) {
            set_error("QUAN layer %u says bias_format %u, which its tier (%s) contradicts",
                      (unsigned)i, (unsigned)e.bias_format, quant_tier_name(ly.tier));
            return false;
        }
    }
    out->corpus.assign(reinterpret_cast<const char*>(p), hdr.corpus_length);
    p += hdr.corpus_length;
    out->excluded.assign(reinterpret_cast<const char*>(p), hdr.excluded_length);
    return true;
}

// --- The quantized prefix of the WGHT payload --------------------------------

size_t quant_weights_bytes(const QuantModel& q) {
    size_t n = 0;
    for (size_t i = 0; i < q.layers.size(); i++) {
        const QuantLayer& ly = q.layers[i];
        n += (size_t)ly.in * (size_t)ly.out * quant_tier_width(ly.tier);
        n += (size_t)ly.out * (layer_bias_is_int32(ly, i) ? sizeof(int32_t) : sizeof(float));
    }
    return n;
}

void quant_weights_serialize(const QuantModel& q, std::vector<uint8_t>* out) {
    out->reserve(out->size() + quant_weights_bytes(q));
    for (size_t i = 0; i < q.layers.size(); i++) {
        const QuantLayer& ly = q.layers[i];
        const uint8_t* wp = nullptr;
        size_t wbytes = (size_t)ly.in * (size_t)ly.out * quant_tier_width(ly.tier);
        switch (ly.tier) {
            case QuantTier::I16F: wp = reinterpret_cast<const uint8_t*>(ly.w16.data()); break;
            case QuantTier::F16:  wp = reinterpret_cast<const uint8_t*>(ly.wh.data());  break;
            case QuantTier::I8F:
            case QuantTier::I8I:  wp = reinterpret_cast<const uint8_t*>(ly.w8.data());  break;
            case QuantTier::FLOAT: wbytes = 0; break;
        }
        if (wp && wbytes) out->insert(out->end(), wp, wp + wbytes);
        if (layer_bias_is_int32(ly, i)) {
            const uint8_t* bp = reinterpret_cast<const uint8_t*>(ly.qbias.data());
            out->insert(out->end(), bp, bp + ly.qbias.size() * sizeof(int32_t));
        } else {
            const uint8_t* bp = reinterpret_cast<const uint8_t*>(ly.fbias.data());
            out->insert(out->end(), bp, bp + ly.fbias.size() * sizeof(float));
        }
    }
}

bool quant_weights_parse(const uint8_t* data, size_t length, QuantModel* q, size_t* consumed) {
    const size_t want = quant_weights_bytes(*q);
    if (length < want) {
        set_error("quantized weight payload is %zu bytes, expected at least %zu", length, want);
        return false;
    }
    const uint8_t* p = data;
    for (size_t i = 0; i < q->layers.size(); i++) {
        QuantLayer& ly = q->layers[i];
        const size_t n = (size_t)ly.in * (size_t)ly.out;
        switch (ly.tier) {
            case QuantTier::I16F:
                ly.w16.resize(n);
                memcpy(ly.w16.data(), p, n * sizeof(int16_t));
                p += n * sizeof(int16_t);
                break;
            case QuantTier::F16:
                ly.wh.resize(n);
                memcpy(ly.wh.data(), p, n * sizeof(uint16_t));
                p += n * sizeof(uint16_t);
                break;
            case QuantTier::I8F:
            case QuantTier::I8I:
                ly.w8.resize(n);
                memcpy(ly.w8.data(), p, n);
                p += n;
                break;
            case QuantTier::FLOAT:
                set_error("layer %zu is FLOAT in a quantized payload", i);
                return false;
        }
        if (layer_bias_is_int32(ly, i)) {
            ly.qbias.resize(ly.out);
            memcpy(ly.qbias.data(), p, (size_t)ly.out * sizeof(int32_t));
            p += (size_t)ly.out * sizeof(int32_t);
        } else {
            ly.fbias.resize(ly.out);
            memcpy(ly.fbias.data(), p, (size_t)ly.out * sizeof(float));
            p += (size_t)ly.out * sizeof(float);
        }
    }
    if (consumed) *consumed = (size_t)(p - data);
    return true;
}

// --- Reading a quantized file ------------------------------------------------

namespace {

// The chunks of one network that this reader needs: LAYR for the widths, QUAN
// for the tiers, WGHT for the bytes. Everything else is skipped, which is why
// this is a reader for the descriptor rather than a second model loader.
struct NetworkQuant {
    bool has_layr = false, has_quan = false, has_wght = false;
    std::vector<format::LayerDef> layers;
    QuantModel q;
    std::vector<uint8_t> wght;
};

bool parse_layr(const uint8_t* d, size_t len, NetworkQuant* nq) {
    if (len < sizeof(format::LayrChunkHeader)) return false;
    format::LayrChunkHeader h;
    memcpy(&h, d, sizeof(h));
    if (len != sizeof(h) + (size_t)h.num_layers * sizeof(format::LayerDef)) return false;
    nq->layers.resize(h.num_layers);
    memcpy(nq->layers.data(), d + sizeof(h), (size_t)h.num_layers * sizeof(format::LayerDef));
    nq->has_layr = true;
    return true;
}

// Give every QUAN layer the widths LAYR states, then read the payload. The
// two chunks are written by one writer and this is where they are made to
// agree; a file whose LAYR says one shape and whose WGHT is sized for another
// is refused here rather than reaching an evaluator.
bool finish_network(NetworkQuant* nq, QuantModel* out) {
    if (!nq->has_quan) { set_error("network has no QUAN chunk"); return false; }
    if (!nq->has_layr) { set_error("network has no LAYR chunk"); return false; }
    if (!nq->has_wght) { set_error("network has no WGHT chunk"); return false; }
    QuantModel& q = nq->q;
    // LAYR holds one entry per layer including the output layer, so a model
    // with N hidden layers has N+1 entries and N QUAN entries.
    if (nq->layers.size() != q.layers.size() + 1) {
        set_error("QUAN describes %zu layers, LAYR has %zu entries (expected %zu)",
                  q.layers.size(), nq->layers.size(), q.layers.size() + 1);
        return false;
    }
    for (size_t i = 0; i < q.layers.size(); i++) {
        q.layers[i].in = nq->layers[i].input_size;
        q.layers[i].out = nq->layers[i].output_size;
    }
    if (nq->wght.size() < sizeof(format::WghtChunkHeader)) {
        set_error("WGHT chunk is shorter than its header");
        return false;
    }
    format::WghtChunkHeader wh;
    memcpy(&wh, nq->wght.data(), sizeof(wh));
    if (wh.weight_format != static_cast<uint32_t>(format::WeightFormat::INT8_QUANTIZED)) {
        set_error("WGHT weight_format is %u, not the quantized format", (unsigned)wh.weight_format);
        return false;
    }
    size_t consumed = 0;
    if (!quant_weights_parse(nq->wght.data() + sizeof(wh), nq->wght.size() - sizeof(wh), &q, &consumed))
        return false;
    *out = q;
    return true;
}

// Walk one network's chunk stream, which is the file body for a single network
// and the SUBN body for an ensemble member.
bool walk_network_chunks(const uint8_t* d, size_t len, NetworkQuant* nq) {
    size_t off = 0;
    while (off + sizeof(format::ChunkHeader) <= len) {
        format::ChunkHeader ch;
        memcpy(&ch, d + off, sizeof(ch));
        if (ch.type == format::END_MAGIC) break;
        off += sizeof(ch);
        if (ch.length > len - off) return false;
        const uint8_t* body = d + off;
        if (ch.type == format::CHUNK_LAYR) {
            if (!parse_layr(body, ch.length, nq)) { set_error("malformed LAYR chunk"); return false; }
        } else if (ch.type == format::CHUNK_QUAN) {
            if (!quan_chunk_parse(body, ch.length, &nq->q)) return false;
            nq->has_quan = true;
        } else if (ch.type == format::CHUNK_WGHT) {
            nq->wght.assign(body, body + ch.length);
            nq->has_wght = true;
        }
        off += ch.length;
    }
    return true;
}

}  // namespace

const char* nn_quant_last_error() { return g_error; }

const char* nn_quant_inference_only_message() {
    return "this model is QUANTIZED, and a quantized model is an inference-only "
           "artifact: it carries no float weights to train, widen, deepen, edit "
           "or take a sub-net from. Use the float master it was quantized from "
           "(tools/quantize_model.cpp writes a separate file and never touches "
           "its input).";
}

bool nn_quant_read_ogxf(const char* path, std::vector<QuantModel>* out,
                        std::vector<std::string>* names) {
    g_error[0] = '\0';
    if (!path || !out) return false;
    out->clear();
    if (names) names->clear();

    FILE* f = fopen(path, "rb");
    if (!f) { set_error("cannot open %s", path); return false; }
    std::vector<uint8_t> buf;
    {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz <= 0 || (size_t)sz > format::MAX_FILE_SIZE) {
            fclose(f);
            set_error("%s is %ld bytes, outside the format's limits", path, sz);
            return false;
        }
        buf.resize((size_t)sz);
        size_t got = fread(buf.data(), 1, buf.size(), f);
        fclose(f);
        if (got != buf.size()) { set_error("short read on %s", path); return false; }
    }
    if (buf.size() < sizeof(format::FileHeader)) { set_error("%s is too short for a header", path); return false; }
    format::FileHeader fh;
    memcpy(&fh, buf.data(), sizeof(fh));
    if (fh.magic != format::OGXF_MAGIC) { set_error("%s is not an OGXF file", path); return false; }

    // Top level: SUBN chunks for an ensemble, or one network's own chunks.
    const uint8_t* d = buf.data();
    const size_t len = buf.size();
    size_t off = sizeof(format::FileHeader);
    NetworkQuant single;
    bool saw_subn = false;
    while (off + sizeof(format::ChunkHeader) <= len) {
        format::ChunkHeader ch;
        memcpy(&ch, d + off, sizeof(ch));
        if (ch.type == format::END_MAGIC) break;
        off += sizeof(ch);
        if (ch.length > len - off) { set_error("chunk at offset %zu runs past the file", off); return false; }
        const uint8_t* body = d + off;
        if (ch.type == format::CHUNK_SUBN) {
            saw_subn = true;
            if (ch.length < sizeof(format::SubnChunkHeader)) { set_error("SUBN chunk is too short"); return false; }
            format::SubnChunkHeader sh;
            memcpy(&sh, body, sizeof(sh));
            const size_t head = sizeof(sh) + sh.name_length;
            if (head > ch.length) { set_error("SUBN name runs past the chunk"); return false; }
            NetworkQuant nq;
            if (!walk_network_chunks(body + head, ch.length - head, &nq)) return false;
            QuantModel q;
            if (!finish_network(&nq, &q)) return false;
            out->push_back(std::move(q));
            if (names) names->push_back(std::string(reinterpret_cast<const char*>(body + sizeof(sh)), sh.name_length));
        } else if (!saw_subn) {
            if (ch.type == format::CHUNK_LAYR) {
                if (!parse_layr(body, ch.length, &single)) { set_error("malformed LAYR chunk"); return false; }
            } else if (ch.type == format::CHUNK_QUAN) {
                if (!quan_chunk_parse(body, ch.length, &single.q)) return false;
                single.has_quan = true;
            } else if (ch.type == format::CHUNK_WGHT) {
                single.wght.assign(body, body + ch.length);
                single.has_wght = true;
            }
        }
        off += ch.length;
    }
    if (!saw_subn) {
        QuantModel q;
        if (!finish_network(&single, &q)) return false;
        out->push_back(std::move(q));
        if (names) names->push_back(std::string());
    }
    if (out->empty()) { set_error("%s carries no quantized network", path); return false; }
    return true;
}

}  // namespace nn
}  // namespace ogx
