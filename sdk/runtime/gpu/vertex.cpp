#include "gpu/vertex.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <dxgiformat.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

#include "app/app.h"
#include "gpu/shaders.h"
#include "gpu/shown_hud.h"
#include "gpu/texture.h"
#include "gpu/vertex_program.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace gpu {

namespace {

constexpr uint32_t kTypeFloat2H = 0x72;  // FLOAT2H
// D3DVSDT_NONE: a FLOAT with no components, the register reads no stream data
constexpr uint32_t kTypeNone = 0x02;

// D3DVSDT: low nibble the kind, high nibble the component count
void Convert(uint32_t type, const uint8_t* p, float* o) {
    o[0] = 0;
    o[1] = 0;
    o[2] = 0;
    o[3] = 1;
    uint32_t kind = type & 15;
    uint32_t n = std::min<uint32_t>((type >> 4) & 15, 4);
    if (type == kTypeFloat2H) {
        float v[3];
        std::memcpy(v, p, 12);
        o[0] = v[0];
        o[1] = v[1];
        o[3] = v[2];
        return;
    }
    switch (kind) {
        case 0:  // D3DCOLOR, bytes B G R A
            o[0] = p[2] / 255.0f;
            o[1] = p[1] / 255.0f;
            o[2] = p[0] / 255.0f;
            o[3] = p[3] / 255.0f;
            break;
        case 1:  // NORMSHORT
            for (uint32_t i = 0; i < n; i++) {
                int16_t s;
                std::memcpy(&s, p + i * 2, 2);
                o[i] = std::max(s / 32767.0f, -1.0f);
            }
            break;
        case 2:  // FLOAT
            std::memcpy(o, p, n * 4);
            break;
        case 4:  // PBYTE
            for (uint32_t i = 0; i < n; i++) o[i] = p[i] / 255.0f;
            break;
        case 5:  // SHORT
            for (uint32_t i = 0; i < n; i++) {
                int16_t s;
                std::memcpy(&s, p + i * 2, 2);
                o[i] = s;
            }
            break;
        case 6: {  // NORMPACKED3, 11 11 10 signed
            uint32_t v;
            std::memcpy(&v, p, 4);
            int32_t x = int32_t(v << 21) >> 21;
            int32_t y = int32_t(v << 10) >> 21;
            int32_t z = int32_t(v) >> 22;
            o[0] = std::max(x / 1023.0f, -1.0f);
            o[1] = std::max(y / 1023.0f, -1.0f);
            o[2] = std::max(z / 511.0f, -1.0f);
            break;
        }
        default:
            break;
    }
}

// A/B switch: 0 converts every vertex on the CPU, the older path
#ifndef XBE_RAW_VERTICES
#define XBE_RAW_VERTICES 1
#endif

// D3DVSDT type as the input assembler reads it: DXGI format, what the vertex shader does after, bytes the format reads
struct HostElement {
    uint8_t format = 0;
    uint8_t decode = kDecodeNone;
    uint8_t bytes = 0;
};
HostElement HostFormat(uint32_t type) {
    switch (type) {
        case 0x12: return {DXGI_FORMAT_R32_FLOAT, kDecodeNone, 4};
        case 0x22: return {DXGI_FORMAT_R32G32_FLOAT, kDecodeNone, 8};
        case 0x32: return {DXGI_FORMAT_R32G32B32_FLOAT, kDecodeNone, 12};
        case 0x42: return {DXGI_FORMAT_R32G32B32A32_FLOAT, kDecodeNone, 16};
        case kTypeFloat2H: return {DXGI_FORMAT_R32G32B32_FLOAT, kDecodeFloat2H, 12};
        case 0x40: return {DXGI_FORMAT_B8G8R8A8_UNORM, kDecodeNone, 4};  // D3DCOLOR, bytes B G R A
        case 0x11: return {DXGI_FORMAT_R16_SNORM, kDecodeNone, 2};
        case 0x21: return {DXGI_FORMAT_R16G16_SNORM, kDecodeNone, 4};
        case 0x31: return {DXGI_FORMAT_R16G16B16A16_SNORM, kDecodeW1, 8};
        case 0x41: return {DXGI_FORMAT_R16G16B16A16_SNORM, kDecodeNone, 8};
        case 0x14: return {DXGI_FORMAT_R8_UNORM, kDecodeNone, 1};
        case 0x24: return {DXGI_FORMAT_R8G8_UNORM, kDecodeNone, 2};
        case 0x34: return {DXGI_FORMAT_R8G8B8A8_UNORM, kDecodeW1, 4};
        case 0x44: return {DXGI_FORMAT_R8G8B8A8_UNORM, kDecodeNone, 4};
        case 0x15: return {DXGI_FORMAT_R16_SINT, kDecodeInt, 2};
        case 0x25: return {DXGI_FORMAT_R16G16_SINT, kDecodeInt, 4};
        case 0x35: return {DXGI_FORMAT_R16G16B16A16_SINT, kDecodeIntW1, 8};
        case 0x45: return {DXGI_FORMAT_R16G16B16A16_SINT, kDecodeInt, 8};
        case 0x16: return {DXGI_FORMAT_R32_UINT, kDecodePacked, 4};
        default: return {};
    }
}

// the index list for a primitive the input assembler has no topology for, or for converted vertices
template <typename F>
void ListIndices(uint32_t prim, uint32_t count, F local, std::vector<uint32_t>& ix, Topology& topology) {
    ix.reserve(size_t(count) * 3);
    topology = Topology::Triangles;
    switch (prim) {
        case 1:  // points
            topology = Topology::Points;
            for (uint32_t i = 0; i < count; i++) ix.push_back(local(i));
            break;
        case 2:  // line list
            topology = Topology::Lines;
            for (uint32_t i = 0; i + 1 < count; i += 2) ix.insert(ix.end(), {local(i), local(i + 1)});
            break;
        case 3:  // line loop
        case 4:  // line strip
            topology = Topology::Lines;
            for (uint32_t i = 0; i + 1 < count; i++) ix.insert(ix.end(), {local(i), local(i + 1)});
            if (prim == 3 && count > 2) ix.insert(ix.end(), {local(count - 1), local(0)});
            break;
        case 5:  // triangle list
            for (uint32_t i = 0; i + 2 < count; i += 3) ix.insert(ix.end(), {local(i), local(i + 1), local(i + 2)});
            break;
        case 6:  // triangle strip
            for (uint32_t i = 0; i + 2 < count; i++) {
                if (i & 1) ix.insert(ix.end(), {local(i + 1), local(i), local(i + 2)});
                else ix.insert(ix.end(), {local(i), local(i + 1), local(i + 2)});
            }
            break;
        case 7:   // fan
        case 10:  // polygon
            for (uint32_t i = 1; i + 1 < count; i++) ix.insert(ix.end(), {local(0), local(i), local(i + 1)});
            break;
        case 8:  // quad list
            for (uint32_t i = 0; i + 3 < count; i += 4) {
                ix.insert(ix.end(), {local(i), local(i + 1), local(i + 2), local(i), local(i + 2), local(i + 3)});
            }
            break;
        case 9:  // quad strip
            for (uint32_t i = 0; i + 3 < count; i += 2) {
                ix.insert(ix.end(), {local(i), local(i + 1), local(i + 2), local(i + 1), local(i + 3), local(i + 2)});
            }
            break;
    }
}

uint32_t TypeBytes(uint32_t t) {
    if (t == kTypeFloat2H) return 12;
    uint32_t kind = t & 15;
    uint32_t n = (t >> 4) & 15;
    switch (kind) {
        case 0: return 4;
        case 1: case 5: return 2 * n;
        case 4: return n;
        case 6: return 4;
        default: return 4 * n;
    }
}

constexpr uint32_t kResData = 4;

void ResetAssembled(Assembled& out) {
    out.vertices.clear();
    out.indices.clear();
    out.regs = 0;
    out.vertex_count = 0;
    out.topology = Topology::Triangles;
    out.strip = false;
    out.decode = 0;
    out.buffer_count = 0;
    out.index_src = nullptr;
    out.index16 = false;
    out.draw_count = 0;
    out.index_count = 0;
    out.base_vertex = 0;
}

// the draw as Assemble got it, plus the vertex range it reads
struct DrawRange {
    uint32_t prim = 0;
    uint32_t start = 0;
    uint32_t count = 0;
    const uint8_t* ip = nullptr;
    uint32_t first = 0;         // lowest index
    uint32_t first_vertex = 0;  // first vertex read, base vertex applied
    uint32_t span = 0;
};

// the input registers fed by a bound stream and the layout they come from
struct Inputs {
    const VertexShader& layout;
    const int* regs;
    int nregs;
};

struct IndexBounds {
    uint32_t first = 0;
    uint32_t last = 0;
};

// the declaration's register layout, or the one an FVF handle stands for, built into fvf_layout
const VertexShader* PickLayout(const State& s, VertexShader& fvf_layout) {
    if (!(s.vs_handle & 1)) {
        FvfInputs(s.vs_handle, fvf_layout);
        return &fvf_layout;
    }
    return s.vs.get();
}

// D3DFVF: an FVF handle with position XYZRHW
bool Pretransformed(const State& s) {
    return !(s.vs_handle & 1) && (s.vs_handle & 0xE) == 0x4;
}

IndexBounds IndexRange(const uint8_t* ip, uint32_t count) {
    uint16_t lo16 = 0xFFFF;
    uint16_t hi16 = 0;
    uint32_t i = 0;
#if defined(__x86_64__) || defined(_M_X64)
    // 8 at a time: SSE2 has signed 16 bit min and max only, so each index is offset by 0x8000 first (Arm: the loop
    // below, which the compiler vectorises)
    if (count >= 16) {
        const __m128i flip = _mm_set1_epi16(int16_t(0x8000));
        __m128i lo = _mm_set1_epi16(0x7FFF), hi = _mm_set1_epi16(int16_t(0x8000));
        for (; i + 8 <= count; i += 8) {
            __m128i v = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(ip + i * 2)), flip);
            lo = _mm_min_epi16(lo, v);
            hi = _mm_max_epi16(hi, v);
        }
        alignas(16) uint16_t l[8], h[8];
        _mm_store_si128(reinterpret_cast<__m128i*>(l), _mm_xor_si128(lo, flip));
        _mm_store_si128(reinterpret_cast<__m128i*>(h), _mm_xor_si128(hi, flip));
        for (int k = 0; k < 8; k++) lo16 = std::min(lo16, l[k]), hi16 = std::max(hi16, h[k]);
    }
#endif
    for (; i < count; i++) {
        uint16_t v;
        std::memcpy(&v, ip + i * 2, 2);
        lo16 = std::min(lo16, v);
        hi16 = std::max(hi16, v);
    }
    return {lo16, hi16};
}

// logical vertex numbers in draw order
uint32_t DrawVertex(const State& s, const DrawRange& d, uint32_t i) {
    if (!d.ip) return d.start + i;
    uint16_t v;
    std::memcpy(&v, d.ip + i * 2, 2);
    return v + s.base_vertex;
}

// the input registers fed by a bound stream, also marked in out.regs
int CollectRegs(const State& s, const VertexShader& layout, int* regs, Assembled& out) {
    int nregs = 0;
    for (int r = 0; r < 16; r++) {
        const auto& in = layout.inputs[size_t(r)];
        if (in.stream < 0 || !in.type || in.type == kTypeNone) continue;
        const auto& st = s.streams[size_t(in.stream)];
        if (!st.vb) continue;
        regs[nregs++] = r;
        out.regs |= uint16_t(1u << r);
    }
    return nregs;
}

uint32_t StrideOf(const State& s, const VertexShader& layout, const VertexShader::Input& in) {
    const auto& st = s.streams[size_t(in.stream)];
    return st.stride ? st.stride : layout.stream_stride[size_t(in.stream)];
}

constexpr uint32_t kStrideAlign = 4;            // the input assembler reads strides in dwords
constexpr uint32_t kElementOffsetEnd = 0x10000;  // the element offset is stored as uint16_t

// a stride the input assembler cannot read (not whole dwords: PGR2's 10 byte NORMSHORT3 meshes) is repacked: each
// vertex's elements copied to aligned places in a whole dword vertex (AddRepacked), cheaper than converting them;
// an element read past the stride takes the next vertex's bytes, as the console does (PGR2 reads a NORMPACKED3 at
// byte 10 of its 10 byte vertices)
uint32_t Restride(uint32_t stride) { return stride % kStrideAlign ? (stride + kStrideAlign - 1) & ~(kStrideAlign - 1) : 0; }

// per stream: whole vertices' worth of the elements' offsets, moved to the buffer's start. 007: Everything or
// Nothing's MI6 Training gives its third enemy's elements offsets of 60172 to 60196 in a 28 byte stride (the mesh
// 2149 vertices into its buffer); the input assembler's limit is 2047, and NVIDIA GPUs hung on them
void StreamShifts(const State& s, const Inputs& inputs, uint32_t* shift) {
    std::fill(shift, shift + 16, ~0u);
    for (int k = 0; k < inputs.nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        shift[in.stream] = std::min(shift[in.stream], in.offset);
    }
    for (int k = 0; k < inputs.nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        uint32_t stride = StrideOf(s, inputs.layout, in);
        if (stride && Restride(stride)) continue;  // copied out vertex by vertex: from its first element (see Restride)
        if (stride && shift[in.stream] >= stride) shift[in.stream] = shift[in.stream] / stride * stride;
        else shift[in.stream] = 0;
    }
}

bool RawReadable(const State& s, const Inputs& inputs) {
    uint32_t shift[16];
    StreamShifts(s, inputs, shift);  // the element offset the input assembler gets is past the stream's shift
    for (int k = 0; k < inputs.nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        HostElement he = HostFormat(in.type);
        uint32_t stride = StrideOf(s, inputs.layout, in);
        uint32_t align = std::min<uint32_t>(he.bytes, 4);
        bool readable = he.format && stride && in.offset - shift[in.stream] < kElementOffsetEnd &&
                        (Restride(stride) || in.offset % align == 0);
        if (!readable) {
            LOG_FIRST(32, "vertex: converted on the CPU: v%d type %02X offset %u stride %u", inputs.regs[k], in.type,
                      in.offset, stride);
            return false;
        }
    }
    return true;
}

// sparse indices: the vertices they read, copied in draw order
void GatherVertices(const State& s, const DrawRange& d, const uint8_t* data, uint32_t stride,
                    std::vector<uint8_t>& g) {
    g.resize(size_t(d.count) * stride);
    for (uint32_t i = 0; i < d.count; i++) {
        std::memcpy(&g[size_t(i) * stride], data + size_t(DrawVertex(s, d, i)) * stride, stride);
    }
}

// returns the buffer slot the stream got; overhang: bytes the stream's elements read past the last vertex's stride
// (a declaration longer than the stride reads the next vertex's bytes, as the console does), dense buffers only
int AddRawBuffer(const State& s, const VertexShader& layout, const VertexShader::Input& in, const DrawRange& d,
                 bool dense, uint32_t overhang, uint32_t shift, Assembled& out) {
    using namespace kernel;
    const auto& st = s.streams[size_t(in.stream)];
    uint32_t stride = StrideOf(s, layout, in);
    const uint8_t* data = static_cast<const uint8_t*>(HostPtr(mem::VirtualFromPhysical(R32(st.vb + kResData)))) + shift;
    int slot = int(out.buffer_count);
    if (dense) {
        out.buffers[out.buffer_count++] = {data + size_t(d.first_vertex) * stride, d.span * stride + overhang, stride};
    } else {
        auto& g = out.gathered[out.buffer_count];
        GatherVertices(s, d, data, stride, g);
        out.buffers[out.buffer_count++] = {g.data(), d.count * stride, stride};
    }
    return slot;
}

// a repacked stream (Restride): each vertex's elements copied to their places in a vertex of wide bytes, in range order
// when dense, else in draw order; an element past the stride reads the next vertex's bytes, as the console does
int AddRepacked(const State& s, const Inputs& inputs, int stream, const DrawRange& d, bool dense, uint32_t shift,
                uint32_t wide, const uint32_t* place, Assembled& out) {
    using namespace kernel;
    struct Part {
        uint32_t from, to, bytes;
    } parts[16];
    int nparts = 0;
    uint32_t stride = 0;
    for (int k = 0; k < inputs.nregs; k++) {
        int reg = inputs.regs[k];
        const auto& in = inputs.layout.inputs[size_t(reg)];
        if (in.stream != stream) continue;
        stride = StrideOf(s, inputs.layout, in);
        parts[nparts++] = {in.offset - shift, place[reg], HostFormat(in.type).bytes};
    }
    const auto& st = s.streams[size_t(stream)];
    const uint8_t* data = static_cast<const uint8_t*>(HostPtr(mem::VirtualFromPhysical(R32(st.vb + kResData)))) + shift;
    int slot = int(out.buffer_count);
    auto& g = out.gathered[out.buffer_count];
    uint32_t n = dense ? d.span : d.count;
    g.assign(size_t(n) * wide, 0);
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* v = data + size_t(dense ? d.first_vertex + i : DrawVertex(s, d, i)) * stride;
        uint8_t* o = &g[size_t(i) * wide];
        for (int p = 0; p < nparts; p++) std::memcpy(o + parts[p].to, v + parts[p].from, parts[p].bytes);
    }
    out.buffers[out.buffer_count++] = {g.data(), n * wide, wide};
    return slot;
}

// primitives the input assembler draws without a rebuilt index list
bool NativePrimitive(uint32_t prim) {
    return prim == 1 || prim == 2 || prim == 4 || prim == 5 || prim == 6;
}

Topology NativeTopology(uint32_t prim) {
    if (prim == 1) return Topology::Points;
    if (prim <= 4) return Topology::Lines;
    return Topology::Triangles;
}

uint32_t MinVertices(uint32_t prim) {
    if (prim == 1) return 1u;
    if (prim <= 4) return 2u;
    return 3u;
}

bool DrawNative(const DrawRange& d, bool dense, Assembled& out) {
    out.strip = d.prim == 4 || d.prim == 6;
    out.topology = NativeTopology(d.prim);
    // XBE_REBASE_INDICES=1 (experiment): the indices copied with the lowest taken off, 32 bit, base vertex 0, in place of
    // the title's 16 bit ones with a negative base vertex
    static const bool rebase = [] {
        const char* e = std::getenv("XBE_REBASE_INDICES");
        bool v = e && *e == '1';
        if (v) LOGR("gpu: XBE_REBASE_INDICES=1, indices rebased on the CPU (base vertex 0)");
        return v;
    }();
    if (d.ip && dense && rebase) {
        out.indices.resize(d.count);
        for (uint32_t i = 0; i < d.count; i++) {
            uint16_t v;
            std::memcpy(&v, d.ip + size_t(i) * 2, 2);
            out.indices[i] = uint32_t(v) - d.first;
        }
        out.index_src = out.indices.data();
        out.index16 = false;
        out.index_count = d.count;
        out.base_vertex = 0;
    } else if (d.ip && dense) {
        out.index_src = d.ip;
        out.index16 = true;
        out.index_count = d.count;
        out.base_vertex = -int32_t(d.first);
    } else {
        out.draw_count = d.count;
    }
    return d.count >= MinVertices(d.prim);
}

bool UseIndexList(Assembled& out) {
    out.index_src = out.indices.data();
    out.index_count = uint32_t(out.indices.size());
    return out.index_count != 0;
}

// a vertex range at most this far over the draw's count is read in place, a sparser one gathered
constexpr uint64_t kDenseSpanPerVertex = 4;
constexpr uint64_t kDenseSpanSlack = 1024;

// every byte the draw's vertices can read, from the lowest index's vertex to the highest's, in committed guest memory:
// a mesh read as garbage (PGR2's DLC cities, objects in a newer layout) has a stream stride like 0xFFFFFFFC, which puts
// its vertices gigabytes outside the guest's 4 GB, and copying them (the GPU renderers copy the range whole) faulted on
// Windows inside memcpy
bool VerticesReadable(const State& s, const Inputs& inputs, const DrawRange& d, uint64_t& bad_from, uint64_t& bad_to) {
    using namespace kernel;
    for (int k = 0; k < inputs.nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        const auto& st = s.streams[size_t(in.stream)];
        uint64_t stride = StrideOf(s, inputs.layout, in);
        uint64_t from = uint64_t(mem::VirtualFromPhysical(R32(st.vb + kResData))) + in.offset + d.first_vertex * stride;
        uint64_t to = from + (d.span ? d.span - 1 : 0) * stride + HostFormat(in.type).bytes;
        bad_from = from;
        bad_to = to;
        if (to > 0x100000000ull) return false;
        for (uint64_t p = from & ~0xFFFull; p < to; p += 0x1000)
            if (!mem::IsCommitted(uint32_t(p))) return false;
    }
    return true;
}

bool AssembleRaw(const State& s, const Inputs& inputs, const DrawRange& d, Assembled& out) {
    bool dense = uint64_t(d.span) <= uint64_t(d.count) * kDenseSpanPerVertex + kDenseSpanSlack;
    int slot[16];
    std::fill(std::begin(slot), std::end(slot), -1);
    uint32_t end[16] = {};  // per stream: the furthest byte an element reads, from the vertex's start
    uint32_t shift[16];
    StreamShifts(s, inputs, shift);
    for (int k = 0; k < inputs.nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        end[in.stream] = std::max(end[in.stream], in.offset - shift[in.stream] + HostFormat(in.type).bytes);
    }
    // repacked streams (Restride): each element's place in the copied vertex, in register order at its alignment
    uint32_t place[16] = {}, wide[16] = {};
    for (int k = 0; k < inputs.nregs; k++) {
        int reg = inputs.regs[k];
        const auto& in = inputs.layout.inputs[size_t(reg)];
        if (!Restride(StrideOf(s, inputs.layout, in))) continue;
        uint32_t bytes = HostFormat(in.type).bytes, align = std::min<uint32_t>(bytes, 4);
        place[reg] = (wide[in.stream] + align - 1) / align * align;
        wide[in.stream] = place[reg] + bytes;
    }
    for (uint32_t& w : wide) w = (w + kStrideAlign - 1) & ~(kStrideAlign - 1);
    for (int k = 0; k < inputs.nregs; k++) {
        int reg = inputs.regs[k];
        const auto& in = inputs.layout.inputs[size_t(reg)];
        if (slot[in.stream] < 0) {
            uint32_t stride = StrideOf(s, inputs.layout, in);
            slot[in.stream] = wide[in.stream]
                                  ? AddRepacked(s, inputs, in.stream, d, dense, shift[in.stream], wide[in.stream], place, out)
                                  : AddRawBuffer(s, inputs.layout, in, d, dense, end[in.stream] > stride ? end[in.stream] - stride : 0,
                                                 shift[in.stream], out);
        }
        HostElement he = HostFormat(in.type);
        uint32_t at = wide[in.stream] ? place[reg] : in.offset - shift[in.stream];
        out.elements[size_t(reg)] = {he.format, uint8_t(slot[in.stream]), uint16_t(at)};
        out.decode |= uint64_t(he.decode) << (reg * 4);
    }
    out.vertex_count = dense ? d.span : d.count;
    if (NativePrimitive(d.prim)) return DrawNative(d, dense, out);
    auto local = [&](uint32_t i) { return dense ? DrawVertex(s, d, i) - d.first_vertex : i; };
    ListIndices(d.prim, d.count, local, out.indices, out.topology);
    return UseIndexList(out);
}

// a vertex range at most this far over the draw's count is converted whole, in range order
constexpr uint64_t kRangedSpanPerVertex = 2;
constexpr uint64_t kRangedSpanSlack = 64;

// converted on the CPU: each element to a float4, vertices in range order when the indices are dense
bool AssembleConverted(const State& s, const Inputs& inputs, const DrawRange& d, Assembled& out) {
    using namespace kernel;
    int nregs = inputs.nregs;
    std::vector<uint32_t> seq(d.count);
    for (uint32_t i = 0; i < d.count; i++) seq[i] = DrawVertex(s, d, i);
    bool ranged = uint64_t(d.span) <= uint64_t(d.count) * kRangedSpanPerVertex + kRangedSpanSlack;
    uint32_t n = ranged ? d.span : d.count;
    out.vertex_count = n;
    out.vertices.resize(size_t(n) * nregs * 4);
    for (int k = 0; k < nregs; k++) {
        const auto& in = inputs.layout.inputs[size_t(inputs.regs[k])];
        const auto& st = s.streams[size_t(in.stream)];
        uint32_t data = mem::VirtualFromPhysical(R32(st.vb + kResData));
        uint32_t stride = StrideOf(s, inputs.layout, in);
        const uint8_t* src = static_cast<const uint8_t*>(HostPtr(data + in.offset));
        for (uint32_t v = 0; v < n; v++) {
            uint32_t id = ranged ? d.first_vertex + v : seq[v];
            Convert(in.type, src + size_t(id) * stride, &out.vertices[(size_t(v) * nregs + k) * 4]);
        }
        out.elements[size_t(inputs.regs[k])] = {DXGI_FORMAT_R32G32B32A32_FLOAT, 0, uint16_t(k * 16)};
    }
    out.buffer_count = 1;
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(out.vertices.data());
    out.buffers[0] = {bytes, uint32_t(out.vertices.size() * 4), uint32_t(nregs * 16)};
    auto local = [&](uint32_t i) { return ranged ? seq[i] - d.first_vertex : i; };
    ListIndices(d.prim, d.count, local, out.indices, out.topology);
    return UseIndexList(out);
}

// app::SetShownHud: a draw of 2D on the frame (pretransformed, or a program moving its position to the screen or by a
// flat 2D matrix) while the shown strip keeps its 2D's shape; the frame's console size in gw x gh
bool ShownHudDraw(const State& s, bool pretransformed, float& gw, float& gh) {
    float uv[4], size = 1;
    const bool tags = !app::ShownTags(&size) || size != 1;
    if (!app::ShownHud(uv) && !tags && !app::ShownHidden(0)) return false;
    uint32_t w = 0, h = 0;
    SurfaceSize(s.rt, w, h);
    gw = float(w) / float(std::max<uint32_t>(s.aa_x, 1)), gh = float(h) / float(std::max<uint32_t>(s.aa_y, 1));
    if (gh < 400 || gw < gh) return false;
    if (pretransformed) return true;
    if (!(s.vs_handle & 1) || !s.vs || s.vs->program.empty()) return false;
    if (s.vs->screen < 0) s.vs->screen = ScreenProgram(s.vs->program) ? 1 : 0;
    if (s.vs->screen == 1) return true;
    if (s.vs->matrix == -2) s.vs->matrix = MatrixProgram(s.vs->program);
    return s.vs->matrix >= 0 && OrthoConstants(s.vsc, s.vs->matrix);
}

// the converted vertices' positions moved piece by piece (gpu/shown_hud.h): a quad list's quads, a triangle list's
// triangles, anything else as one piece. A program's position is taken to follow its input's x and y in a straight
// line (2D: scaled, turned, moved): the input is moved by what the screen position should move, through the inverse
// of the program's 2x2 (run on the CPU at the vertex and a unit away in x and in y)
void KeepHudShape(const State& s, uint32_t prim, Assembled& a, float gw, float gh) {
    const uint32_t n = a.vertex_count;
    if (!n || n > 4096 || !(a.regs & 1) || a.vertices.empty()) return;
    const size_t regs = a.vertices.size() / (size_t(n) * 4);
    const size_t k0 = a.elements[0].offset / 16;
    if (!regs || k0 >= regs) return;
    int slot[16];
    for (int r = 0; r < 16; r++) slot[r] = (a.regs >> r) & 1 ? int(a.elements[size_t(r)].offset / 16) : -1;
    const bool program = !a.pretransformed;
    // each vertex's screen x and y, the 2x2 from its input x and y to them (jx: d screen / d input x), a name tag's
    // mark (app::SetShownTags: a colour's alpha 254 of 255)
    struct Vert {
        float x = 0, y = 0, jxx = 1, jxy = 0, jyx = 0, jyy = 1;
        bool ok = true, tag = false;
    };
    std::vector<Vert> vs(n);
    for (uint32_t v = 0; v < n; v++) {
        Vert& q = vs[v];
        const float* in = &a.vertices[(size_t(v) * regs + k0) * 4];
        for (int r = 1; r < 16; r++)
            if (slot[r] >= 0) {
                const float al = a.vertices[(size_t(v) * regs + size_t(slot[r])) * 4 + 3];
                if (al > 0.9955f && al < 0.9967f) q.tag = true;
            }
        if (!program) {
            q.x = in[0], q.y = in[1];
            continue;
        }
        float out[3][2];
        for (int pass = 0; pass < 3; pass++) {
            vp::VertexProgram p{s};
            for (int r = 0; r < 16; r++) {
                const float* f = slot[r] >= 0 ? &a.vertices[(size_t(v) * regs + size_t(slot[r])) * 4] : s.vattr[size_t(r)].data();
                p.in[r] = vp::V(f[0], f[1], f[2], f[3]);
            }
            if (pass) p.in[0][pass - 1] += 1;
            p.Run(s.vs->program);
            // a screen program's w is its own (NightFire's 2^24 - 1); a matrix's is 1 in 2D
            if (s.vs->screen != 1 && std::fabs(p.out[0][3] - 1) > 1e-3f) q.ok = false;
            out[pass][0] = p.out[0][0], out[pass][1] = p.out[0][1];
        }
        q.x = out[0][0], q.y = out[0][1];
        q.jxx = out[1][0] - q.x, q.jyx = out[1][1] - q.y;  // input x one more
        q.jxy = out[2][0] - q.x, q.jyy = out[2][1] - q.y;  // input y one more
        if (std::fabs(q.jxx * q.jyy - q.jxy * q.jyx) < 1e-9f) q.ok = false;
    }
    // the pieces: runs of the index list (6 a quad, 3 a triangle), else the whole draw
    std::vector<uint32_t> all;
    const std::vector<uint32_t>* ix = &a.indices;
    if (a.indices.empty()) {
        all.resize(n);
        for (uint32_t v = 0; v < n; v++) all[v] = v;
        ix = &all;
    }
    size_t step = ix->size();
    if (a.topology == Topology::Triangles && !a.strip && !a.indices.empty()) step = prim == 8 ? 6 : prim == 5 ? 3 : step;
    if (!step) return;
    struct Piece {
        size_t first;
        float l = 1e30f, r = -1e30f, t = 1e30f, b = -1e30f;
        bool good = true, tag = false;
        int group = -1;
    };
    std::vector<Piece> pieces;
    for (size_t i = 0; i + step <= ix->size(); i += step) {
        Piece p{i};
        for (size_t j = i; j < i + step; j++) {
            const uint32_t v = (*ix)[j];
            if (v >= n || !vs[v].ok) {
                p.good = false;
                break;
            }
            p.tag |= vs[v].tag;
            p.l = std::min(p.l, vs[v].x), p.r = std::max(p.r, vs[v].x), p.t = std::min(p.t, vs[v].y), p.b = std::max(p.b, vs[v].y);
        }
        pieces.push_back(p);
    }
    // a name tag's letters together (next to each other on one line): one piece for its place
    struct Box {
        float l, r, t, b;
    };
    std::vector<Box> groups;
    float part[4];
    const bool prop = app::ShownHudProportional() && app::ShownHud(part);
    std::vector<uint8_t> group_tag;
    for (size_t i = 0; i < pieces.size(); i++) {
        Piece& p = pieces[i];
        // name tags, and with app::SetShownHudProportional every string's letters (and pieces side by side)
        if (!p.good || !(p.tag || prop)) continue;
        int g = -1;
        for (size_t k = 0; k < groups.size() && g < 0; k++) {
            if (bool(group_tag[k]) != p.tag) continue;
            const Box& b = groups[k];
            const float h = std::max(b.b - b.t, p.b - p.t);
            if (std::fabs((p.t + p.b) - (b.t + b.b)) * 0.5f < h * 0.6f + 1 && p.l < b.r + h && p.r > b.l - h) g = int(k);
        }
        if (g < 0) {
            g = int(groups.size());
            groups.push_back({p.l, p.r, p.t, p.b});
            group_tag.push_back(p.tag ? 1 : 0);
        }
        Box& b = groups[size_t(g)];
        b.l = std::min(b.l, p.l), b.r = std::max(b.r, p.r), b.t = std::min(b.t, p.t), b.b = std::max(b.b, p.b);
        p.group = g;
    }
    // app::SetShownHidden: a hidden picture's pieces, and what is drawn on them (the radar's marks: within the last
    // places the picture was drawn at, kept a while as it is drawn at the same place frame after frame)
    thread_local std::vector<Box> hidden_at;
    if (!app::ShownHidden(0)) hidden_at.clear();
    const bool hidden = s.textures[0] && app::ShownHidden(s.textures[0]);
    std::vector<uint8_t> moved(n, 0);
    for (const Piece& p : pieces) {
        if (!p.good) continue;
        bool hide = false;
        if (hidden) {
            hide = true;
            bool known = false;
            for (const Box& b : hidden_at) known |= std::fabs(b.l - p.l) < 1 && std::fabs(b.t - p.t) < 1 && std::fabs(b.r - p.r) < 1;
            if (!known) {
                if (hidden_at.size() >= 8) hidden_at.erase(hidden_at.begin());
                hidden_at.push_back({p.l, p.r, p.t, p.b});
            }
        } else if ((p.group < 0 || !p.tag) && !hidden_at.empty()) {
            const float cx = (p.l + p.r) * 0.5f, cy = (p.t + p.b) * 0.5f;
            for (const Box& b : hidden_at)
                hide |= cx >= b.l && cx <= b.r && cy >= b.t && cy <= b.b && p.r - p.l <= b.r - b.l && p.b - p.t <= b.b - b.t;
        }
        PieceMove m;
        if (hide) m.hide = true;
        else m = p.group >= 0 ? ShownHudPiece(groups[size_t(p.group)].l, groups[size_t(p.group)].r,
                                                         groups[size_t(p.group)].t, groups[size_t(p.group)].b, gw, gh, p.tag)
                                       : ShownHudPiece(p.l, p.r, p.t, p.b, gw, gh);
        if (!m.Moves()) continue;
        for (size_t j = p.first; j < p.first + step; j++) {
            const uint32_t v = (*ix)[j];
            if (moved[v]) continue;
            moved[v] = 1;
            const Vert& q = vs[v];
            // where it should be on the screen (left out: far above it), and the input that puts it there
            const float x = m.hide ? q.x : q.x * m.sx + m.ox, y = m.hide ? -100000.0f : q.y * m.sy + m.oy;
            const float ex = x - q.x, ey = y - q.y, det = q.jxx * q.jyy - q.jxy * q.jyx;
            float* in = &a.vertices[(size_t(v) * regs + k0) * 4];
            in[0] += (ex * q.jyy - ey * q.jxy) / det;
            in[1] += (ey * q.jxx - ex * q.jyx) / det;
        }
    }
}

}  // namespace

// the environment variable XBE_RAW_VERTICES=0 or 1 overrides the build's choice
bool g_raw_vertices = [] {
    const char* e = std::getenv("XBE_RAW_VERTICES");
    return e && *e ? *e != '0' : bool(XBE_RAW_VERTICES);
}();

void FvfInputs(uint32_t fvf, VertexShader& vs) {
    vs.inputs.fill({});
    uint32_t off = 0;
    auto add = [&](int reg, uint32_t type) {
        vs.inputs[size_t(reg)] = {0, off, type};
        off += TypeBytes(type);
    };
    // D3DFVF: position 0xE, normal 0x10, point size 0x20, diffuse 0x40, specular 0x80, texture count bits 8 to 11,
    // sizes from bit 16
    switch (fvf & 0xE) {
        case 0x2: add(0, 0x32); break;
        case 0x4: add(0, 0x42); break;
        case 0x6: case 0x8: case 0xA: case 0xC: {
            add(0, 0x32);
            uint32_t weights = ((fvf & 0xE) - 0x4) / 2;
            add(1, 0x02 | (weights << 4));
            break;
        }
        default: break;
    }
    if (fvf & 0x10) add(2, 0x32);
    if (fvf & 0x20) add(6, 0x12);
    if (fvf & 0x40) add(3, 0x40);
    if (fvf & 0x80) add(4, 0x40);
    uint32_t tex = (fvf >> 8) & 15;
    static const uint32_t kTexType[4] = {0x22, 0x32, 0x42, 0x12};
    for (uint32_t i = 0; i < tex && i < 4; i++) add(int(9 + i), kTexType[(fvf >> (16 + i * 2)) & 3]);
    vs.stream_stride.fill(0);
    vs.stream_stride[0] = off;
}

bool Assemble(const State& state, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* ip, Assembled& out) {
    ResetAssembled(out);
    if (!count || prim < 1 || prim > 10) return false;

    // SetVertexShaderInput: its layout and streams in place of the shader's declaration and SetStreamSource's
    // only the fields assembly reads (streams, base_vertex, vs, vs_handle) are copied: the whole State is tens of KB
    static thread_local State input_state;
    VertexShader input_layout;
    if (state.input_active) {
        input_state.streams = state.input_streams;
        input_state.base_vertex = state.base_vertex;
        input_state.vs = state.vs;
        input_state.vs_handle = state.vs_handle;
        input_layout.inputs = state.input_layout;
    }
    const State& s = state.input_active ? input_state : state;

    VertexShader fvf_layout;
    const VertexShader* layout = state.input_active ? &input_layout : PickLayout(s, fvf_layout);
    out.pretransformed = Pretransformed(s);
    if (!layout) return false;

    // the vertex range the draw reads
    IndexBounds bounds = {0, count - 1};
    if (ip) bounds = IndexRange(ip, count);
    out.index_first = bounds.first;
    out.index_last = bounds.last;
    DrawRange d;
    d.prim = prim;
    d.start = start;
    d.count = count;
    d.ip = ip;
    d.first = bounds.first;
    d.first_vertex = ip ? bounds.first + s.base_vertex : start;
    d.span = bounds.last - bounds.first + 1;

    int regs[16];
    int nregs = CollectRegs(s, *layout, regs, out);
    if (!nregs) return false;
    Inputs inputs = {*layout, regs, nregs};
    uint64_t bad_from = 0, bad_to = 0;
    if (!VerticesReadable(s, inputs, d, bad_from, bad_to)) {
        LOG_FIRST(8, "gpu: a draw reads vertices outside the guest's memory (vertices %u to %u, %u drawn, bytes %llX to "
                  "%llX): left out", d.first_vertex, d.first_vertex + d.span - 1, d.count,
                  (unsigned long long)bad_from, (unsigned long long)bad_to);
        return false;
    }

    // the guest's own vertices when the input assembler can read every element of them
    // app::SetShownHud: 2D on the frame converted, its pieces kept at their shape (gpu/shown_hud.h)
    float gw = 0, gh = 0;
    const bool hud = ShownHudDraw(state, out.pretransformed, gw, gh);
    bool raw = !hud && g_raw_vertices && RawReadable(s, inputs);
    if (raw) return AssembleRaw(s, inputs, d, out);
    const bool assembled = AssembleConverted(s, inputs, d, out);
    if (assembled && hud) KeepHudShape(state, prim, out, gw, gh);
    return assembled;
}

}  // namespace gpu
