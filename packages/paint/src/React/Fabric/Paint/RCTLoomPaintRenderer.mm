/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTLoomPaintRenderer.h"

#import <CoreText/CoreText.h>
#import <UIKit/UIKit.h>
#import <simd/simd.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

enum Op { kRRect = 1, kCircle = 2, kOval = 3, kLine = 4, kArc = 5, kPath = 6, kText = 7, kPush = 10, kPop = 11, kClip = 12 };
constexpr int kHeader = 12;
constexpr int kMaxStops = 16;
constexpr int kMaxClips = 4;
constexpr float kPi = 3.14159265358979f;

// Shader source: compiled when the first painted view renders. The shader outputs the shape's premultiplied result;
// the blend mode is the pipeline's blend state (multiply takes two passes to match Skia's formula exactly).
NSString *const kShaderSource = @R"MSL(
#include <metal_stdlib>
using namespace metal;

struct PaintU { float4 hdr; float4 g; float4 pos[4]; float4 col[16]; };
struct ClipU { float4 m; float4 t; float4 rect; float4 rad; };
struct ShapeU {
  float4 mat; float4 trn; float4 misc; float4 shd; float4 shc; float4 flags;
  float4 g0; float4 g1; float4 box; float4 vp; float4 mr0; float4 mr1; float4 mr2;
  PaintU fill; PaintU stroke; ClipU clips[4];
  float4 pad[7];
};
struct VOut { float4 pos [[position]]; float2 local; float2 pix; uint iid [[flat]]; };

vertex VOut loomPaintVertex(uint vid [[vertex_id]], uint iid [[instance_id]], constant ShapeU *SA [[buffer(0)]]) {
  constant ShapeU &S = SA[iid];
  float2 c = float2(vid & 1, vid >> 1);
  float2 lp = mix(S.box.xy, S.box.zw, c);
  float2 pix = float2(S.mat.x * lp.x + S.mat.z * lp.y + S.trn.x, S.mat.y * lp.x + S.mat.w * lp.y + S.trn.y);
  VOut o;
  o.pos = float4(pix.x / S.vp.x * 2.0 - 1.0, 1.0 - pix.y / S.vp.y * 2.0, 0.0, 1.0);
  o.local = lp;
  o.pix = pix;
  o.iid = iid;
  return o;
}

float erfA(float x) {
  float s = x < 0.0 ? -1.0 : 1.0;
  x = fabs(x);
  float t = 1.0 / (1.0 + 0.3275911 * x);
  float y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-x * x);
  return s * y;
}

float sdRRect(float2 p, float2 b, float4 r4) {
  float r = p.x > 0.0 ? (p.y > 0.0 ? r4.z : r4.y) : (p.y > 0.0 ? r4.w : r4.x);
  float2 q = fabs(p) - b + r;
  return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

float sdEllipse(float2 p, float2 ab) {
  float k0 = length(p / ab);
  float k1 = length(p / (ab * ab));
  return k1 > 1e-9 ? k0 * (k0 - 1.0) / k1 : -min(ab.x, ab.y);
}

float2 rot(float2 p, float a) { float c = cos(a), s = sin(a); return float2(c * p.x + s * p.y, -s * p.x + c * p.y); }

float sdWedge(float2 a, float h) {
  float2 dir = float2(cos(h), sin(h));
  float m = length(a - dir * max(dot(a, dir), 0.0));
  return m * sign(dir.x * a.y - dir.y * a.x);
}

float sdArcFill(float2 p, float r, float a0, float sw, bool useCenter) {
  if (fabs(sw) >= 6.2831853) return length(p) - r;
  float h = fabs(sw) * 0.5;
  float2 q = rot(p, a0 + sw * 0.5);
  float dDisc = length(q) - r;
  if (useCenter) {
    float2 a = float2(q.x, fabs(q.y));
    float2 dir = float2(cos(h), sin(h));
    float m = length(a - dir * clamp(dot(a, dir), 0.0, r));
    return max(dDisc, m * sign(dir.x * a.y - dir.y * a.x));
  }
  return max(dDisc, r * cos(h) - q.x);
}

float sdArcStroke(float2 p, float r, float a0, float sw, float width, int cap) {
  float hw = width * 0.5;
  if (fabs(sw) >= 6.2831853) return fabs(length(p) - r) - hw;
  float h = fabs(sw) * 0.5;
  float2 q = rot(p, a0 + sw * 0.5);
  float ring = fabs(length(q) - r) - hw;
  if (cap == 1) {
    float ang = atan2(q.y, q.x);
    float dc;
    if (fabs(ang) <= h) {
      dc = fabs(length(q) - r);
    } else {
      float2 e = float2(r * cos(h), r * sin(h));
      dc = min(length(q - e), length(q - float2(e.x, -e.y)));
    }
    return dc - hw;
  }
  if (cap == 2) h = min(h + hw / max(r, 1e-3), 3.1415926);
  return max(ring, sdWedge(float2(q.x, fabs(q.y)), h));
}

float sdLine(float2 p, float2 a, float2 b, float width, int cap) {
  float hw = width * 0.5;
  float2 d = b - a;
  float L = length(d);
  float2 pa = p - a;
  if (L < 1e-5) return length(pa) - hw;
  float2 u = d / L;
  float x = dot(pa, u);
  float y = u.x * pa.y - u.y * pa.x;
  if (cap == 1) {
    float2 q = float2(clamp(x, 0.0, L), 0.0);
    return length(float2(x, y) - q) - hw;
  }
  if (cap == 2) return max(fabs(y) - hw, fabs(x - L * 0.5) - (L * 0.5 + hw));
  return max(fabs(y) - hw, max(-x, x - L));
}

float rowInset(float y, float r, float hh, bool top) {
  float dy = top ? r - (y + hh) : y - (hh - r);
  if (r <= 0.0 || dy <= 0.0) return 0.0;
  return r - sqrt(max(r * r - dy * dy, 0.0));
}

// Gaussian blur of a rounded rect or ellipse centered at the origin: the rows of the shape are integrated against
// the Gaussian and each row's span is the exact erf difference.
float blurShape(float2 p, float hw, float hh, float4 rad, float sigma, bool ellipse) {
  if (hw <= 0.0 || hh <= 0.0) return 0.0;
  float acc = 0.0, wsum = 0.0;
  const float step = 0.25;
  const float inv = 0.70710678;
  for (int i = -12; i <= 12; i++) {
    float t = float(i) * step;
    float wt = 0.5 * (erfA((t + step * 0.5) * inv) - erfA((t - step * 0.5) * inv));
    wsum += wt;
    float y0 = p.y + (t - step * 0.5) * sigma;
    float y1 = p.y + (t + step * 0.5) * sigma;
    float frac = clamp((min(y1, hh) - max(y0, -hh)) / max(y1 - y0, 1e-6), 0.0, 1.0);
    if (frac <= 0.0) continue;
    float y = clamp(0.5 * (y0 + y1), -hh, hh);
    float xl, xr;
    if (ellipse) {
      float w = hw * sqrt(max(1.0 - (y / hh) * (y / hh), 0.0));
      xl = -w; xr = w;
    } else {
      xl = -hw + max(rowInset(y, rad.x, hh, true), rowInset(y, rad.w, hh, false));
      xr = hw - max(rowInset(y, rad.y, hh, true), rowInset(y, rad.z, hh, false));
    }
    float h = 0.5 * (erfA((p.x - xl) / (sigma * 1.41421356)) - erfA((p.x - xr) / (sigma * 1.41421356)));
    acc += wt * frac * clamp(h, 0.0, 1.0);
  }
  return acc / max(wsum, 1e-6);
}

float4 stopColor(constant PaintU &P, float t) {
  int n = int(P.hdr.y);
  if (n <= 0) return float4(0.0);
  float p0 = P.pos[0].x;
  if (t <= p0) return P.col[0];
  for (int i = 1; i < n; i++) {
    float pi = P.pos[i >> 2][i & 3];
    if (t < pi) {
      float pp = P.pos[(i - 1) >> 2][(i - 1) & 3];
      float f = pi > pp ? (t - pp) / (pi - pp) : 1.0;
      return mix(P.col[i - 1], P.col[i], f);
    }
  }
  return P.col[n - 1];
}

float4 paintAt(constant PaintU &P, float2 p) {
  int kind = int(P.hdr.x);
  if (kind == 0) return float4(0.0);
  if (kind == 1) return P.col[0];
  float t;
  if (kind == 2) {
    float2 a = P.g.xy, d = P.g.zw - P.g.xy;
    float dd = dot(d, d);
    t = dd > 1e-12 ? dot(p - a, d) / dd : 0.0;
  } else if (kind == 3) {
    t = P.g.z > 1e-9 ? length(p - P.g.xy) / P.g.z : 1.0;
  } else {
    float2 d = p - P.g.xy;
    t = (atan2(d.y, d.x) - P.g.z) / 6.2831853;
    t = t - floor(t);
  }
  return stopColor(P, clamp(t, 0.0, 1.0));
}

float maskCov(texture2d<float> tex, float4 r, float2 lp) {
  if (r.z <= 0.0 || r.w <= 0.0) return 0.0;
  float2 uv = (lp - r.xy) / r.zw;
  if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) return 0.0;
  constexpr sampler s(filter::linear, address::clamp_to_edge);
  return tex.sample(s, uv).r;
}

fragment float4 loomPaintFragment(VOut in [[stage_in]], constant ShapeU *SA [[buffer(0)]],
    texture2d<float> mf [[texture(0)]], texture2d<float> ms [[texture(1)]], texture2d<float> msh [[texture(2)]]) {
  constant ShapeU &S = SA[in.iid];
  float2 lp = in.local;
  float k = S.trn.z;
  int type = int(S.trn.w);
  bool hasFill = S.flags.x > 0.5, hasStroke = S.flags.y > 0.5, hasShadow = S.shd.w > 0.5;
  bool castStroke = S.flags.w > 0.5;
  float sw = S.misc.z;
  int cap = int(S.misc.w);
  float sigma = max(S.shd.z, 1e-4);
  float fcov = 0.0, scov = 0.0, shcov = 0.0;
  float2 sp = lp - S.shd.xy;

  if (type == 0) {
    float2 c = S.g0.xy, b = S.g0.zw;
    float d = sdRRect(lp - c, b, S.g1);
    fcov = hasFill ? clamp(0.5 - d * k, 0.0, 1.0) : 0.0;
    scov = hasStroke ? clamp(0.5 - (fabs(d) - sw * 0.5) * k, 0.0, 1.0) : 0.0;
    if (hasShadow) {
      float2 q = sp - c;
      if (castStroke) {
        float hs = sw * 0.5;
        float4 ro = S.g1 + float4(S.g1 > 0.0) * hs;
        float4 ri = max(S.g1 - hs, 0.0);
        float o = blurShape(q, b.x + hs, b.y + hs, ro, sigma, false);
        float i = blurShape(q, b.x - hs, b.y - hs, ri, sigma, false);
        shcov = max(o - i, 0.0);
      } else {
        shcov = blurShape(q, b.x, b.y, S.g1, sigma, false);
      }
    }
  } else if (type == 1) {
    float2 c = S.g0.xy, ab = S.g0.zw;
    float d = sdEllipse(lp - c, ab);
    fcov = hasFill ? clamp(0.5 - d * k, 0.0, 1.0) : 0.0;
    scov = hasStroke ? clamp(0.5 - (fabs(d) - sw * 0.5) * k, 0.0, 1.0) : 0.0;
    if (hasShadow) {
      float2 q = sp - c;
      if (castStroke) {
        float hs = sw * 0.5;
        float o = blurShape(q, ab.x + hs, ab.y + hs, float4(0.0), sigma, true);
        float i = blurShape(q, ab.x - hs, ab.y - hs, float4(0.0), sigma, true);
        shcov = max(o - i, 0.0);
      } else {
        shcov = blurShape(q, ab.x, ab.y, float4(0.0), sigma, true);
      }
    }
  } else if (type == 2) {
    float2 c = S.g0.xy;
    float r = S.g0.z, a0 = S.g0.w, sweep = S.g1.x;
    bool useCenter = S.g1.y > 0.5;
    float df = hasFill ? sdArcFill(lp - c, r, a0, sweep, useCenter) : 1e9;
    float ds = hasStroke ? sdArcStroke(lp - c, r, a0, sweep, sw, cap) : 1e9;
    fcov = hasFill ? clamp(0.5 - df * k, 0.0, 1.0) : 0.0;
    scov = hasStroke ? clamp(0.5 - ds * k, 0.0, 1.0) : 0.0;
    if (hasShadow) {
      float d = castStroke ? sdArcStroke(sp - c, r, a0, sweep, sw, cap) : sdArcFill(sp - c, r, a0, sweep, useCenter);
      shcov = 0.5 * (1.0 - erfA(d / (sigma * 1.41421356)));
    }
  } else if (type == 3) {
    float ds = sdLine(lp, S.g0.xy, S.g0.zw, sw, cap);
    scov = hasStroke ? clamp(0.5 - ds * k, 0.0, 1.0) : 0.0;
    if (hasShadow) {
      float d = sdLine(sp, S.g0.xy, S.g0.zw, sw, cap);
      shcov = 0.5 * (1.0 - erfA(d / (sigma * 1.41421356)));
    }
  } else {
    fcov = hasFill ? maskCov(mf, S.mr0, lp) : 0.0;
    scov = hasStroke ? maskCov(ms, S.mr1, lp) : 0.0;
    shcov = hasShadow ? maskCov(msh, S.mr2, sp) : 0.0;
  }

  float4 res = float4(0.0);
  if (hasShadow) {
    float a = S.shc.a * shcov;
    res = float4(S.shc.rgb * a, a);
  }
  if (hasFill) {
    float4 c = paintAt(S.fill, lp);
    float a = c.a * fcov;
    res = float4(c.rgb * a, a) + res * (1.0 - a);
  }
  if (hasStroke) {
    float4 c = paintAt(S.stroke, lp);
    float a = c.a * scov;
    res = float4(c.rgb * a, a) + res * (1.0 - a);
  }
  res *= S.misc.x;
  int nclip = int(S.flags.z);
  for (int i = 0; i < nclip; i++) {
    float2 cl = float2(S.clips[i].m.x * in.pix.x + S.clips[i].m.z * in.pix.y + S.clips[i].t.x,
                       S.clips[i].m.y * in.pix.x + S.clips[i].m.w * in.pix.y + S.clips[i].t.y);
    float d = sdRRect(cl - S.clips[i].rect.xy, S.clips[i].rect.zw, S.clips[i].rad);
    res *= clamp(0.5 - d * S.clips[i].t.z, 0.0, 1.0);
  }
  return res;
}

struct QuadOut { float4 pos [[position]]; float2 uv; };
vertex QuadOut loomQuadVertex(uint vid [[vertex_id]]) {
  float2 p = float2((vid << 1) & 2, vid & 2);
  QuadOut o;
  o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
  o.uv = float2(p.x, 1.0 - p.y);
  return o;
}
fragment float4 loomQuadFragment(QuadOut in [[stage_in]], texture2d<float> tex [[texture(0)]]) {
  constexpr sampler s(filter::nearest, address::clamp_to_edge);
  return tex.sample(s, in.uv);
}
)MSL";

struct PaintU { simd_float4 hdr; simd_float4 g; simd_float4 pos[4]; simd_float4 col[16]; };
struct ClipU { simd_float4 m; simd_float4 t; simd_float4 rect; simd_float4 rad; };
struct ShapeU {
  simd_float4 mat, trn, misc, shd, shc, flags, g0, g1, box, vp, mr0, mr1, mr2;
  PaintU fill, stroke;
  ClipU clips[kMaxClips];
  simd_float4 pad[7];
};
static_assert(sizeof(ShapeU) == 1280, "ShapeU must match the shader's layout and 256-byte offset alignment");

struct PaintD {
  int kind = 0;
  int n = 0;
  float g[4] = {0, 0, 0, 0};
  float pos[kMaxStops] = {};
  float col[kMaxStops][4] = {};
};

struct Cmd {
  int op = 0;
  float v[8] = {};
  size_t pathStart = 0;
  int pathCount = 0;
  // Text: the outline of the string at its origin (owned by the text cache) and where it sits.
  const float *pathPtr = nullptr;
  float ox = 0, oy = 0;
  float opacity = 1;
  int blend = 0;
  PaintD fill, stroke;
  float width = 0;
  int cap = 0, join = 0;
  float blur = 0, dx = 0, dy = 0, sc[4] = {};
};

struct Xf {
  float a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
};

Xf compose(const Xf &p, const Xf &c)
{
  return {
      p.a * c.a + p.c * c.b,
      p.b * c.a + p.d * c.b,
      p.a * c.c + p.c * c.d,
      p.b * c.c + p.d * c.d,
      p.a * c.tx + p.c * c.ty + p.tx,
      p.b * c.tx + p.d * c.ty + p.ty};
}

struct Reader {
  const float *f;
  size_t i, end;
  bool ok = true;
  float next()
  {
    if (i >= end) {
      ok = false;
      return 0;
    }
    float v = f[i++];
    return std::isfinite(v) ? v : 0;
  }
  bool has(size_t n) const
  {
    return i + n <= end;
  }
};

int toInt(float v, int lo, int hi)
{
  return (int)std::min<float>((float)hi, std::max<float>((float)lo, v));
}

void readPaint(Reader &r, PaintD &p)
{
  p = PaintD();
  p.kind = toInt(r.next(), 0, 4);
  if (p.kind == 0) {
    return;
  }
  if (p.kind == 1) {
    for (int i = 0; i < 4; i++) {
      p.col[0][i] = std::min(1.0f, std::max(0.0f, r.next()));
    }
    p.n = 1;
    return;
  }
  const int head = p.kind == 2 ? 4 : 3;
  for (int i = 0; i < head; i++) {
    p.g[i] = r.next();
  }
  if (p.kind == 4) {
    p.g[2] = p.g[2] * kPi / 180.0f;
  }
  const int n = toInt(r.next(), 0, 1 << 20);
  if (!r.has((size_t)n * 5)) {
    r.ok = false;
    return;
  }
  if (n == 0) {
    p.kind = 0;
    return;
  }
  const int keep = std::min(n, kMaxStops);
  for (int s = 0; s < keep; s++) {
    const int src = keep == n ? s : (int)std::lround((double)s * (n - 1) / (keep - 1));
    const float *e = r.f + r.i + (size_t)src * 5;
    float pos = std::isfinite(e[0]) ? std::min(1.0f, std::max(0.0f, e[0])) : 0;
    if (s > 0) {
      pos = std::max(pos, p.pos[s - 1]);
    }
    p.pos[s] = pos;
    for (int c = 0; c < 4; c++) {
      p.col[s][c] = std::isfinite(e[1 + c]) ? std::min(1.0f, std::max(0.0f, e[1 + c])) : 0;
    }
  }
  r.i += (size_t)n * 5;
  p.n = keep;
  if (keep == 1) {
    p.kind = 1;
  }
}

bool readStyle(Reader &r, Cmd &c)
{
  c.opacity = std::min(1.0f, std::max(0.0f, r.next()));
  c.blend = toInt(r.next(), 0, 3);
  readPaint(r, c.fill);
  c.width = std::max(0.0f, r.next());
  if (c.width > 0) {
    c.cap = toInt(r.next(), 0, 2);
    c.join = toInt(r.next(), 0, 2);
    readPaint(r, c.stroke);
    if (c.stroke.kind == 0) {
      c.width = 0;
    }
  } else {
    c.stroke = PaintD();
  }
  c.blur = std::max(0.0f, r.next());
  if (c.blur > 0) {
    c.dx = r.next();
    c.dy = r.next();
    for (int i = 0; i < 4; i++) {
      c.sc[i] = std::min(1.0f, std::max(0.0f, r.next()));
    }
  }
  return r.ok;
}

uint64_t hashFloats(const float *f, size_t n, uint64_t h);

struct TextOutline {
  std::vector<float> data;
  int count = 0;
  float width = 0;
};
using TextCache = std::unordered_map<uint64_t, std::shared_ptr<TextOutline>>;

UIFontWeight uiWeight(float w)
{
  static const float at[9] = {100, 200, 300, 400, 500, 600, 700, 800, 900};
  static const float to[9] = {-0.8f, -0.6f, -0.4f, 0.0f, 0.23f, 0.3f, 0.4f, 0.56f, 0.62f};
  if (w <= at[0]) return to[0];
  for (int i = 1; i < 9; i++) {
    if (w <= at[i]) return to[i - 1] + (to[i] - to[i - 1]) * (w - at[i - 1]) / (at[i] - at[i - 1]);
  }
  return to[8];
}

static void appendCodePoint(NSMutableString *s, uint32_t u)
{
  if (u == 0 || u > 0x10FFFF || (u >= 0xD800 && u <= 0xDFFF)) return;
  const uint32_t le = CFSwapInt32HostToLittle(u);
  NSString *piece = [[NSString alloc] initWithBytes:&le length:4 encoding:NSUTF32LittleEndianStringEncoding];
  if (piece != nil) [s appendString:piece];
}

// The glyph outlines of `text` in `family` at `weight` and `size`, in points with the baseline at y = 0 and y down.
std::shared_ptr<TextOutline> makeOutline(const float *family, int familyLength, const float *text, int textLength, float size, float weight)
{
  NSMutableString *name = [NSMutableString string];
  for (int i = 0; i < familyLength; i++) appendCodePoint(name, (uint32_t)family[i]);
  NSMutableString *string = [NSMutableString string];
  for (int i = 0; i < textLength; i++) appendCodePoint(string, (uint32_t)text[i]);
  UIFont *font = nil;
  const UIFontWeight w = uiWeight(weight);
  if (name.length > 0) {
    UIFontDescriptor *d = [UIFontDescriptor fontDescriptorWithFontAttributes:@{
      UIFontDescriptorFamilyAttribute : name,
      UIFontDescriptorTraitsAttribute : @{UIFontWeightTrait : @(w)}
    }];
    font = [UIFont fontWithDescriptor:d size:size];
  }
  if (font == nil) font = [UIFont systemFontOfSize:size weight:w];
  auto out = std::make_shared<TextOutline>();
  NSAttributedString *as = [[NSAttributedString alloc] initWithString:string attributes:@{NSFontAttributeName : font}];
  CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as);
  out->width = (float)CTLineGetTypographicBounds(line, NULL, NULL, NULL);
  CFArrayRef runs = CTLineGetGlyphRuns(line);
  for (CFIndex r = 0; r < CFArrayGetCount(runs); r++) {
    CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
    const CFIndex n = CTRunGetGlyphCount(run);
    if (n <= 0) continue;
    CFDictionaryRef attrs = CTRunGetAttributes(run);
    CTFontRef runFont = (CTFontRef)CFDictionaryGetValue(attrs, kCTFontAttributeName);
    std::vector<CGGlyph> glyphs((size_t)n);
    std::vector<CGPoint> positions((size_t)n);
    CTRunGetGlyphs(run, CFRangeMake(0, 0), glyphs.data());
    CTRunGetPositions(run, CFRangeMake(0, 0), positions.data());
    for (CFIndex g = 0; g < n; g++) {
      CGPathRef gp = CTFontCreatePathForGlyph(runFont, glyphs[(size_t)g], NULL);
      if (gp == NULL) continue;
      struct Ctx { TextOutline *out; CGPoint at; } ctx{out.get(), positions[(size_t)g]};
      CGPathApply(gp, &ctx, [](void *info, const CGPathElement *e) {
        auto *c = (Ctx *)info;
        auto put = [&](CGPoint p) {
          c->out->data.push_back((float)(c->at.x + p.x));
          c->out->data.push_back((float)(-(c->at.y + p.y)));
        };
        switch (e->type) {
          case kCGPathElementMoveToPoint: c->out->data.push_back(0); put(e->points[0]); break;
          case kCGPathElementAddLineToPoint: c->out->data.push_back(1); put(e->points[0]); break;
          case kCGPathElementAddQuadCurveToPoint: c->out->data.push_back(2); put(e->points[0]); put(e->points[1]); break;
          case kCGPathElementAddCurveToPoint: c->out->data.push_back(3); put(e->points[0]); put(e->points[1]); put(e->points[2]); break;
          case kCGPathElementCloseSubpath: c->out->data.push_back(4); break;
        }
        c->out->count++;
      });
      CGPathRelease(gp);
    }
  }
  CFRelease(line);
  return out;
}

// Decodes [from, to) of the frame; false when any op is truncated or unknown.
bool decode(const float *f, size_t from, size_t to, std::vector<Cmd> &out, TextCache &texts)
{
  out.clear();
  Reader r{f, from, to};
  while (r.i < to) {
    Cmd c;
    c.op = toInt(r.next(), 0, 1000);
    switch (c.op) {
      case kRRect:
        for (int i = 0; i < 8; i++) c.v[i] = r.next();
        break;
      case kCircle:
        for (int i = 0; i < 3; i++) c.v[i] = r.next();
        break;
      case kOval:
      case kLine:
        for (int i = 0; i < 4; i++) c.v[i] = r.next();
        break;
      case kArc:
        for (int i = 0; i < 6; i++) c.v[i] = r.next();
        break;
      case kPath: {
        c.v[0] = r.next() > 0.5f ? 1 : 0;
        const int n = toInt(r.next(), 0, 1 << 24);
        c.pathStart = r.i;
        c.pathCount = n;
        for (int s = 0; s < n && r.ok; s++) {
          const int type = toInt(r.next(), 0, 4);
          static const int operands[5] = {2, 2, 4, 6, 0};
          if (!r.has((size_t)operands[type])) {
            r.ok = false;
            break;
          }
          r.i += operands[type];
        }
        break;
      }
      case kText: {
        if (!r.has(6)) {
          r.ok = false;
          break;
        }
        const float x = r.next(), y = r.next(), size = r.next(), weight = r.next();
        const int align = toInt(r.next(), 0, 2);
        const int familyLength = toInt(r.next(), 0, 64);
        if (!r.has((size_t)familyLength + 1)) {
          r.ok = false;
          break;
        }
        const float *family = f + r.i;
        r.i += familyLength;
        const int textLength = toInt(r.next(), 0, 512);
        if (!r.has((size_t)textLength)) {
          r.ok = false;
          break;
        }
        const float *text = f + r.i;
        r.i += textLength;
        uint64_t key = hashFloats(family, (size_t)familyLength, 1469598103934665603ULL);
        key = hashFloats(text, (size_t)textLength, key);
        const float sw[2] = {size, weight};
        key = hashFloats(sw, 2, key);
        auto &slot = texts[key];
        if (!slot) slot = makeOutline(family, familyLength, text, textLength, std::max(size, 0.1f), weight);
        c.op = kPath;
        c.v[0] = 0;
        c.pathPtr = slot->data.data();
        c.pathCount = slot->count;
        c.ox = x - (align == 1 ? slot->width / 2 : align == 2 ? slot->width : 0);
        c.oy = y;
        break;
      }
      case kPush:
        for (int i = 0; i < 7; i++) c.v[i] = r.next();
        break;
      case kPop:
        break;
      case kClip:
        for (int i = 0; i < 8; i++) c.v[i] = r.next();
        break;
      default:
        return false;
    }
    if (((c.op >= kRRect && c.op <= kPath) || c.pathPtr != nullptr) && r.ok) {
      readStyle(r, c);
    }
    if (!r.ok) {
      return false;
    }
    out.push_back(std::move(c));
  }
  return true;
}

struct Pt {
  float x, y;
};
struct Sub {
  std::vector<Pt> pts;
  bool closed = false;
};

void flattenPath(const float *f, const Cmd &c, float tol, std::vector<Sub> &subs)
{
  subs.clear();
  if (c.pathPtr != nullptr) f = c.pathPtr;
  size_t i = c.pathPtr != nullptr ? 0 : c.pathStart;
  Pt cur{0, 0};
  auto sane = [](float v) { return std::isfinite(v) ? v : 0.0f; };
  for (int s = 0; s < c.pathCount; s++) {
    const int type = toInt(f[i++], 0, 4);
    switch (type) {
      case 0: {
        subs.emplace_back();
        cur = {sane(f[i]), sane(f[i + 1])};
        subs.back().pts.push_back(cur);
        i += 2;
        break;
      }
      case 1: {
        if (subs.empty()) {
          subs.emplace_back();
          subs.back().pts.push_back(cur);
        }
        cur = {sane(f[i]), sane(f[i + 1])};
        subs.back().pts.push_back(cur);
        i += 2;
        break;
      }
      case 2: {
        if (subs.empty()) {
          subs.emplace_back();
          subs.back().pts.push_back(cur);
        }
        const Pt p1{sane(f[i]), sane(f[i + 1])}, p2{sane(f[i + 2]), sane(f[i + 3])};
        const float dd = std::hypot(cur.x - 2 * p1.x + p2.x, cur.y - 2 * p1.y + p2.y);
        const int n = std::min(200, std::max(1, (int)std::ceil(std::sqrt(dd / (4 * tol)))));
        for (int k = 1; k <= n; k++) {
          const float t = (float)k / n, u = 1 - t;
          subs.back().pts.push_back({u * u * cur.x + 2 * u * t * p1.x + t * t * p2.x, u * u * cur.y + 2 * u * t * p1.y + t * t * p2.y});
        }
        cur = p2;
        i += 4;
        break;
      }
      case 3: {
        if (subs.empty()) {
          subs.emplace_back();
          subs.back().pts.push_back(cur);
        }
        const Pt p1{sane(f[i]), sane(f[i + 1])}, p2{sane(f[i + 2]), sane(f[i + 3])}, p3{sane(f[i + 4]), sane(f[i + 5])};
        const float m = std::max(
            std::hypot(cur.x - 2 * p1.x + p2.x, cur.y - 2 * p1.y + p2.y),
            std::hypot(p1.x - 2 * p2.x + p3.x, p1.y - 2 * p2.y + p3.y));
        const int n = std::min(200, std::max(1, (int)std::ceil(std::sqrt(0.75f * m / tol))));
        for (int k = 1; k <= n; k++) {
          const float t = (float)k / n, u = 1 - t;
          const float b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
          subs.back().pts.push_back({b0 * cur.x + b1 * p1.x + b2 * p2.x + b3 * p3.x, b0 * cur.y + b1 * p1.y + b2 * p2.y + b3 * p3.y});
        }
        cur = p3;
        i += 6;
        break;
      }
      default: {
        if (!subs.empty()) {
          subs.back().closed = true;
          cur = subs.back().pts.front();
        }
        break;
      }
    }
  }
}

using Poly = std::vector<Pt>;

float area(const Poly &p)
{
  float a = 0;
  for (size_t i = 0; i < p.size(); i++) {
    const Pt &u = p[i], &v = p[(i + 1) % p.size()];
    a += u.x * v.y - v.x * u.y;
  }
  return a;
}

void addPositive(std::vector<Poly> &out, Poly p)
{
  if (p.size() < 3) {
    return;
  }
  if (area(p) < 0) {
    std::reverse(p.begin(), p.end());
  }
  out.push_back(std::move(p));
}

void addDisc(std::vector<Poly> &out, Pt c, float r, float tol)
{
  const int n = std::min(96, std::max(8, (int)std::ceil(kPi / std::acos(std::max(0.0f, 1 - tol / std::max(r, tol))))));
  Poly p;
  for (int i = 0; i < n; i++) {
    const float a = 2 * kPi * i / n;
    p.push_back({c.x + r * std::cos(a), c.y + r * std::sin(a)});
  }
  addPositive(out, std::move(p));
}

void strokePolys(const std::vector<Sub> &subs, float width, int cap, int join, float tol, std::vector<Poly> &out)
{
  const float hw = width * 0.5f;
  for (const Sub &sub : subs) {
    std::vector<Pt> pts;
    for (const Pt &p : sub.pts) {
      if (pts.empty() || std::hypot(p.x - pts.back().x, p.y - pts.back().y) > 1e-6f) {
        pts.push_back(p);
      }
    }
    bool closed = sub.closed;
    if (closed && pts.size() > 1 && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) <= 1e-6f) {
      pts.pop_back();
    }
    if (pts.size() == 1) {
      if (cap == 1) {
        addDisc(out, pts[0], hw, tol);
      } else if (cap == 2 && closed) {
        addPositive(out, {{pts[0].x - hw, pts[0].y - hw}, {pts[0].x + hw, pts[0].y - hw}, {pts[0].x + hw, pts[0].y + hw}, {pts[0].x - hw, pts[0].y + hw}});
      }
      continue;
    }
    if (pts.size() < 2) {
      continue;
    }
    const size_t n = pts.size();
    const size_t segs = closed ? n : n - 1;
    auto normal = [&](size_t s) {
      const Pt &a = pts[s], &b = pts[(s + 1) % n];
      const float l = std::hypot(b.x - a.x, b.y - a.y);
      return Pt{-(b.y - a.y) / l, (b.x - a.x) / l};
    };
    for (size_t s = 0; s < segs; s++) {
      Pt a = pts[s], b = pts[(s + 1) % n];
      const Pt nm = normal(s);
      if (!closed && cap == 2) {
        const float l = std::hypot(b.x - a.x, b.y - a.y);
        const Pt d{(b.x - a.x) / l, (b.y - a.y) / l};
        if (s == 0) a = {a.x - d.x * hw, a.y - d.y * hw};
        if (s == segs - 1) b = {b.x + d.x * hw, b.y + d.y * hw};
      }
      addPositive(out, {{a.x + nm.x * hw, a.y + nm.y * hw}, {b.x + nm.x * hw, b.y + nm.y * hw}, {b.x - nm.x * hw, b.y - nm.y * hw}, {a.x - nm.x * hw, a.y - nm.y * hw}});
    }
    const size_t jfrom = closed ? 0 : 1, jto = closed ? n : n - 1;
    for (size_t v = jfrom; v < jto; v++) {
      const Pt c = pts[v];
      const Pt n1 = normal((v + n - 1) % n), n2 = normal(v);
      const float cross = n1.x * n2.y - n1.y * n2.x;
      if (std::fabs(cross) < 1e-6f && n1.x * n2.x + n1.y * n2.y > 0) {
        continue;
      }
      if (join == 1) {
        addDisc(out, c, hw, tol);
        continue;
      }
      const float side = cross > 0 ? -1.0f : 1.0f;
      const Pt p1{c.x + side * n1.x * hw, c.y + side * n1.y * hw}, p2{c.x + side * n2.x * hw, c.y + side * n2.y * hw};
      const float cosHalf = std::sqrt(std::max(0.0f, (1 + n1.x * n2.x + n1.y * n2.y) * 0.5f));
      if (join == 0 && cosHalf > 0.2f) {
        const Pt m{n1.x + n2.x, n1.y + n2.y};
        const float ml = std::hypot(m.x, m.y);
        const float len = hw / std::max(cosHalf, 1e-3f);
        const Pt tip{c.x + side * m.x / ml * len, c.y + side * m.y / ml * len};
        addPositive(out, {c, p1, tip, p2});
      } else {
        addPositive(out, {c, p1, p2});
      }
    }
    if (!closed && cap == 1) {
      addDisc(out, pts.front(), hw, tol);
      addDisc(out, pts.back(), hw, tol);
    }
  }
}

void addEdge(float *a, int stride, int w, int h, float x0, float y0, float x1, float y1)
{
  if (y0 == y1) {
    return;
  }
  float dir = 1;
  if (y0 > y1) {
    std::swap(x0, x1);
    std::swap(y0, y1);
    dir = -1;
  }
  if (y1 <= 0 || y0 >= (float)h) {
    return;
  }
  const float dxdy = (x1 - x0) / (y1 - y0);
  float x = x0;
  if (y0 < 0) {
    x -= y0 * dxdy;
    y0 = 0;
  }
  if (y1 > (float)h) {
    y1 = (float)h;
  }
  const int ys = (int)y0, ye = (int)std::ceil(y1);
  const float fw = (float)w;
  for (int y = ys; y < ye && y < h; y++) {
    float *row = a + (size_t)y * stride;
    const float dy = std::min((float)(y + 1), y1) - std::max((float)y, y0);
    const float xn = x + dxdy * dy;
    const float d = dy * dir;
    float xa = std::min(x, xn), xb = std::max(x, xn);
    x = xn;
    xa = std::min(fw, std::max(0.0f, xa));
    xb = std::min(fw, std::max(0.0f, xb));
    const float x0f = std::floor(xa);
    const int x0i = (int)x0f;
    const int x1i = (int)std::ceil(xb);
    if (x1i <= x0i + 1) {
      const float xmf = 0.5f * (xa + xb) - x0f;
      row[x0i] += d - d * xmf;
      row[x0i + 1] += d * xmf;
    } else {
      const float s = 1.0f / (xb - xa);
      const float xf = xa - x0f;
      const float a0 = 0.5f * s * (1 - xf) * (1 - xf);
      const float x1f = xb - (float)x1i + 1;
      const float am = 0.5f * s * x1f * x1f;
      row[x0i] += d * a0;
      if (x1i == x0i + 2) {
        row[x0i + 1] += d * (1 - a0 - am);
      } else {
        const float a1 = s * (1.5f - xf);
        row[x0i + 1] += d * (a1 - a0);
        for (int xi = x0i + 2; xi < x1i - 1; xi++) {
          row[xi] += d * s;
        }
        const float a2 = a1 + (float)(x1i - x0i - 3) * s;
        row[x1i - 1] += d * (1 - a2 - am);
      }
      row[x1i] += d * am;
    }
  }
}

void boxBlur(std::vector<float> &buf, int w, int h, int radius)
{
  if (radius <= 0) {
    return;
  }
  std::vector<float> tmp(std::max(w, h));
  const float norm = 1.0f / (2 * radius + 1);
  for (int y = 0; y < h; y++) {
    float *row = buf.data() + (size_t)y * w;
    float acc = 0;
    for (int x = -radius; x <= radius; x++) {
      if (x >= 0 && x < w) acc += row[x];
    }
    for (int x = 0; x < w; x++) {
      tmp[x] = acc * norm;
      const int add = x + radius + 1, sub = x - radius;
      if (add < w) acc += row[add];
      if (sub >= 0) acc -= row[sub];
    }
    std::memcpy(row, tmp.data(), sizeof(float) * w);
  }
  for (int x = 0; x < w; x++) {
    float acc = 0;
    for (int y = -radius; y <= radius; y++) {
      if (y >= 0 && y < h) acc += buf[(size_t)y * w + x];
    }
    for (int y = 0; y < h; y++) {
      tmp[y] = acc * norm;
      const int add = y + radius + 1, sub = y - radius;
      if (add < h) acc += buf[(size_t)add * w + x];
      if (sub >= 0) acc -= buf[(size_t)sub * w + x];
    }
    for (int y = 0; y < h; y++) buf[(size_t)y * w + x] = tmp[y];
  }
}

uint64_t hashFloats(const float *f, size_t n, uint64_t h)
{
  for (size_t i = 0; i < n; i++) {
    uint32_t b;
    std::memcpy(&b, f + i, 4);
    h = (h ^ b) * 1099511628211ULL;
  }
  return h;
}

constexpr size_t kMaskBudget = 8u << 20;

struct Mask {
  id<MTLTexture> tex = nil;
  float rect[4] = {0, 0, 0, 0};
  uint64_t used = 0;
  size_t bytes = 0;
};

} // namespace

bool RCTLoomPaintReadHeader(const float *f, size_t n, RCTLoomPaintHeader *h)
{
  if (f == nullptr || n < (size_t)kHeader || f[0] != 1.0f) {
    return false;
  }
  for (int i = 1; i < kHeader; i++) {
    if (!std::isfinite(f[i])) {
      return false;
    }
  }
  const float total = f[6], above = f[5];
  if (total < kHeader || total > (float)n || above < kHeader || above > total) {
    return false;
  }
  h->bleedTop = std::max(0.0f, f[1]);
  h->bleedRight = std::max(0.0f, f[2]);
  h->bleedBottom = std::max(0.0f, f[3]);
  h->bleedLeft = std::max(0.0f, f[4]);
  h->aboveStart = (size_t)above;
  h->total = (size_t)total;
  const auto inside = [](float v, float lo, float hi, size_t fallback) { return (v >= lo && v <= hi) ? (size_t)v : fallback; };
  h->belowRunStart = inside(f[7], kHeader, above, kHeader);
  h->belowRunEnd = std::max(h->belowRunStart, inside(f[8], kHeader, above, kHeader));
  h->aboveRunStart = inside(f[9], above, total, (size_t)above);
  h->aboveRunEnd = std::max(h->aboveRunStart, inside(f[10], above, total, (size_t)above));
  h->programId = f[11];
  return true;
}

@implementation RCTLoomPaintRenderer {
  id<MTLLibrary> _library;
  id<MTLRenderPipelineState> _pipelines[5];
  id<MTLRenderPipelineState> _quadPipeline;
  id<MTLTexture> _dummy;
  std::mutex _lock;
  std::unordered_map<uint64_t, Mask> _masks;
  size_t _maskBytes;
  uint64_t _tick;
  std::vector<Cmd> _cmds;
  TextCache _texts;
  std::vector<Sub> _subs;
  std::vector<Poly> _polys;
  std::vector<float> _accum;
  std::vector<uint8_t> _bytes;
  NSMutableArray<id<MTLBuffer>> *_uniformPool;
}

+ (instancetype)shared
{
  static RCTLoomPaintRenderer *renderer;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device != nil) {
      renderer = [[RCTLoomPaintRenderer alloc] initWithDevice:device];
    }
  });
  return renderer;
}

- (instancetype)initWithDevice:(id<MTLDevice>)device
{
  if (self = [super init]) {
    _device = device;
    _uniformPool = [NSMutableArray array];
    _queue = [device newCommandQueue];
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                 width:1
                                                                                height:1
                                                                             mipmapped:NO];
    _dummy = [device newTextureWithDescriptor:d];
  }
  return self;
}

- (id<MTLRenderPipelineState>)pipelineForBlend:(int)blend pass:(int)pass
{
  const int index = blend == 3 ? 3 + pass : blend;
  if (_pipelines[index] != nil) {
    return _pipelines[index];
  }
  NSError *error = nil;
  if (_library == nil) {
    _library = [_device newLibraryWithSource:kShaderSource options:nil error:&error];
    if (_library == nil) {
      NSLog(@"Loom paint: shader compilation failed: %@", error);
      return nil;
    }
  }
  MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
  desc.vertexFunction = [_library newFunctionWithName:@"loomPaintVertex"];
  desc.fragmentFunction = [_library newFunctionWithName:@"loomPaintFragment"];
  MTLRenderPipelineColorAttachmentDescriptor *c = desc.colorAttachments[0];
  c.pixelFormat = MTLPixelFormatBGRA8Unorm;
  c.blendingEnabled = YES;
  c.rgbBlendOperation = MTLBlendOperationAdd;
  c.alphaBlendOperation = MTLBlendOperationAdd;
  switch (index) {
    case 1: // plus
      c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
      c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOne;
      break;
    case 2: // screen
      c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
      c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceColor;
      break;
    case 3: // multiply, pass 1: s*d + d*(1-sa), alpha unchanged
      c.sourceRGBBlendFactor = MTLBlendFactorDestinationColor;
      c.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
      c.sourceAlphaBlendFactor = MTLBlendFactorZero;
      c.destinationAlphaBlendFactor = MTLBlendFactorOne;
      break;
    case 4: // multiply, pass 2: s*(1-da) added
      c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOneMinusDestinationAlpha;
      c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOne;
      break;
    default: // normal
      c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
      c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
      break;
  }
  _pipelines[index] = [_device newRenderPipelineStateWithDescriptor:desc error:&error];
  if (_pipelines[index] == nil) {
    NSLog(@"Loom paint: pipeline creation failed: %@", error);
  }
  return _pipelines[index];
}

- (void)prewarm
{
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    std::lock_guard<std::mutex> guard(self->_lock);
    [self pipelineForBlend:0 pass:0];
  });
}

- (void)trimCaches
{
  std::lock_guard<std::mutex> guard(_lock);
  _masks.clear();
  _texts.clear();
  _maskBytes = 0;
  [_uniformPool removeAllObjects];
}

#pragma mark - Masks

// Rasterizes one path layer (0 fill, 1 stroke, 2 shadow) into an A8 coverage texture in local units at `density`
// texels per unit. Cached by the path's content, its style and the density.
- (const Mask *)maskFor:(const Cmd &)c frame:(const float *)f layer:(int)layer density:(float)density
{
  size_t segFloats = 0;
  const size_t start = c.pathPtr != nullptr ? 0 : c.pathStart;
  if (c.pathPtr != nullptr) f = c.pathPtr;
  {
    size_t i = start;
    static const int operands[5] = {2, 2, 4, 6, 0};
    for (int s = 0; s < c.pathCount; s++) {
      i += 1 + operands[toInt(f[i], 0, 4)];
    }
    segFloats = i - start;
  }
  const float bin = std::round(std::log2(std::max(density, 1e-3f)) * 4);
  const bool castFill = c.fill.kind != 0 || c.width <= 0 || c.stroke.kind == 0;
  float style[8] = {(float)layer, c.v[0], bin, c.width, (float)c.cap, (float)c.join, c.blur * (layer == 2), (float)castFill};
  uint64_t key = hashFloats(f + start, segFloats, 1469598103934665603ULL);
  key = hashFloats(style, 8, key);
  auto it = _masks.find(key);
  _tick++;
  if (it != _masks.end()) {
    it->second.used = _tick;
    return &it->second;
  }
  const float dens = std::exp2(bin / 4);
  const float tol = 0.1f / dens;
  flattenPath(f, c, tol, _subs);
  _polys.clear();
  const bool stroked = layer == 1 || (layer == 2 && !castFill);
  if (stroked) {
    strokePolys(_subs, c.width, c.cap, c.join, tol, _polys);
  } else {
    for (const Sub &s : _subs) {
      if (s.pts.size() >= 3) _polys.push_back(s.pts);
    }
  }
  float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
  for (const Poly &p : _polys) {
    for (const Pt &q : p) {
      x0 = std::min(x0, q.x);
      y0 = std::min(y0, q.y);
      x1 = std::max(x1, q.x);
      y1 = std::max(y1, q.y);
    }
  }
  Mask mask;
  if (x0 > x1) {
    _masks[key] = mask;
    return &_masks[key];
  }
  const float sigma = layer == 2 ? c.blur * 0.5f : 0;
  const float pad = 2.0f / dens + 3 * sigma;
  x0 -= pad;
  y0 -= pad;
  x1 += pad;
  y1 += pad;
  float d = dens;
  int w = (int)std::ceil((x1 - x0) * d), h = (int)std::ceil((y1 - y0) * d);
  if (std::max(w, h) > 4096) {
    d *= 4096.0f / std::max(w, h);
    w = (int)std::ceil((x1 - x0) * d);
    h = (int)std::ceil((y1 - y0) * d);
  }
  w = std::max(w, 1);
  h = std::max(h, 1);
  const int stride = w + 2;
  _accum.assign((size_t)stride * h, 0.0f);
  for (const Poly &p : _polys) {
    for (size_t i = 0; i < p.size(); i++) {
      const Pt &a = p[i], &b = p[(i + 1) % p.size()];
      addEdge(_accum.data(), stride, w, h, (a.x - x0) * d, (a.y - y0) * d, (b.x - x0) * d, (b.y - y0) * d);
    }
  }
  std::vector<float> cov((size_t)w * h);
  const bool evenOdd = !stroked && c.v[0] > 0.5f;
  for (int y = 0; y < h; y++) {
    float acc = 0;
    for (int x = 0; x < w; x++) {
      acc += _accum[(size_t)y * stride + x];
      float v = std::fabs(acc);
      if (evenOdd) {
        v = v - 2 * std::floor(v * 0.5f);
        v = v > 1 ? 2 - v : v;
      } else {
        v = std::min(v, 1.0f);
      }
      cov[(size_t)y * w + x] = v;
    }
  }
  if (sigma > 0) {
    const float sp = sigma * d;
    const int box = std::max(1, (int)std::lround((std::sqrt(4 * sp * sp + 1) - 1) * 0.5f));
    for (int pass = 0; pass < 3; pass++) {
      boxBlur(cov, w, h, box);
    }
  }
  _bytes.resize((size_t)w * h);
  for (size_t i = 0; i < _bytes.size(); i++) {
    _bytes[i] = (uint8_t)std::lround(std::min(1.0f, std::max(0.0f, cov[i])) * 255);
  }
  MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                width:w
                                                                               height:h
                                                                            mipmapped:NO];
  mask.tex = [_device newTextureWithDescriptor:td];
  [mask.tex replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:_bytes.data() bytesPerRow:w];
  mask.rect[0] = x0;
  mask.rect[1] = y0;
  mask.rect[2] = (float)w / d;
  mask.rect[3] = (float)h / d;
  mask.used = _tick;
  mask.bytes = _bytes.size();
  // Least recently used masks go first; the ones drawn in the last few lookups stay.
  while (_maskBytes + mask.bytes > kMaskBudget && !_masks.empty()) {
    auto oldest = _masks.begin();
    for (auto m = _masks.begin(); m != _masks.end(); ++m) {
      if (m->second.used < oldest->second.used) oldest = m;
    }
    if (oldest->second.used + 4 >= _tick) {
      break;
    }
    _maskBytes -= oldest->second.bytes;
    _masks.erase(oldest);
  }
  _maskBytes += mask.bytes;
  if (_bytes.capacity() > (1u << 20)) {
    std::vector<uint8_t>().swap(_bytes);
  }
  _masks[key] = mask;
  return &_masks[key];
}

#pragma mark - Drawing

static PaintU makePaint(const PaintD &p)
{
  PaintU u;
  std::memset(&u, 0, sizeof(u));
  u.hdr = simd_make_float4((float)p.kind, (float)p.n, 0, 0);
  u.g = simd_make_float4(p.g[0], p.g[1], p.g[2], p.g[3]);
  for (int i = 0; i < p.n; i++) {
    u.pos[i >> 2][i & 3] = p.pos[i];
    u.col[i] = simd_make_float4(p.col[i][0], p.col[i][1], p.col[i][2], p.col[i][3]);
  }
  return u;
}

- (BOOL)compositeTexture:(id<MTLTexture>)source onto:(id<MTLTexture>)texture commandBuffer:(id<MTLCommandBuffer>)cb
{
  if (source == nil || texture == nil || [self pipelineForBlend:0 pass:0] == nil) {
    return NO;
  }
  if (_quadPipeline == nil) {
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.vertexFunction = [_library newFunctionWithName:@"loomQuadVertex"];
    desc.fragmentFunction = [_library newFunctionWithName:@"loomQuadFragment"];
    MTLRenderPipelineColorAttachmentDescriptor *c = desc.colorAttachments[0];
    c.pixelFormat = MTLPixelFormatBGRA8Unorm;
    c.blendingEnabled = YES;
    c.rgbBlendOperation = c.alphaBlendOperation = MTLBlendOperationAdd;
    c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
    c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    NSError *error = nil;
    _quadPipeline = [_device newRenderPipelineStateWithDescriptor:desc error:&error];
    if (_quadPipeline == nil) {
      NSLog(@"Loom paint: pipeline creation failed: %@", error);
      return NO;
    }
  }
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = texture;
  pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
  [enc setRenderPipelineState:_quadPipeline];
  [enc setFragmentTexture:source atIndex:0];
  [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  [enc endEncoding];
  return YES;
}

- (BOOL)encodeFrame:(const float *)f
              count:(size_t)count
            section:(int)section
              scale:(float)scale
              clear:(BOOL)clear
            texture:(id<MTLTexture>)texture
      commandBuffer:(id<MTLCommandBuffer>)cb
{
  return [self encodeFrame:f count:count section:section part:0 scale:scale clear:clear texture:texture commandBuffer:cb];
}

- (BOOL)encodeFrame:(const float *)f
              count:(size_t)count
            section:(int)section
               part:(int)part
              scale:(float)scale
              clear:(BOOL)clear
            texture:(id<MTLTexture>)texture
      commandBuffer:(id<MTLCommandBuffer>)cb
{
  return [self encodeFrame:f count:count section:section part:part origin:CGPointZero scale:scale clear:clear texture:texture commandBuffer:cb];
}

- (BOOL)encodeFrame:(const float *)f
              count:(size_t)count
            section:(int)section
               part:(int)part
             origin:(CGPoint)origin
              scale:(float)scale
              clear:(BOOL)clear
            texture:(id<MTLTexture>)texture
      commandBuffer:(id<MTLCommandBuffer>)cb
{
  std::lock_guard<std::mutex> guard(_lock);
  RCTLoomPaintHeader head;
  if (!RCTLoomPaintReadHeader(f, count, &head) || !(scale > 0) || texture == nil) {
    return NO;
  }
  size_t from = section == 0 ? (size_t)kHeader : head.aboveStart;
  size_t to = section == 0 ? head.aboveStart : head.total;
  const size_t staticFrom = section == 0 ? head.belowRunStart : head.aboveRunStart;
  const size_t staticTo = section == 0 ? head.belowRunEnd : head.aboveRunEnd;
  if (part == 1) {
    from = staticFrom;
    to = staticTo;
  } else if (part == 2) {
    to = staticFrom;
  } else if (part == 3) {
    from = staticTo;
  }
  if (_texts.size() > 64) {
    _texts.clear();
  }
  if (!decode(f, from, to, _cmds, _texts)) {
    return NO;
  }
  if ([self pipelineForBlend:0 pass:0] == nil) {
    return NO;
  }
  MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture = texture;
  pass.colorAttachments[0].loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
  pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
  pass.colorAttachments[0].storeAction = MTLStoreActionStore;
  id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
  const float vw = (float)texture.width, vh = (float)texture.height;

  // One shared buffer holds the frame's uniforms instead of a pooled allocation per draw.
  constexpr size_t kSlot = (sizeof(ShapeU) + 255) & ~(size_t)255;
  constexpr size_t kChunk = kSlot * 1024;
  NSMutableArray<id<MTLBuffer>> *usedBuffers = [NSMutableArray array];
  id<MTLBuffer> ub = nil;
  size_t ubUsed = kChunk;
  id<MTLTexture> __unsafe_unretained boundTex[3] = {nil, nil, nil};
  id<MTLRenderPipelineState> __unsafe_unretained boundPipeline = nil;
  id<MTLBuffer> __unsafe_unretained runBuf = nil;
  id<MTLTexture> runTex[3] = {nil, nil, nil};
  size_t runStart = 0;
  NSUInteger runCount = 0;
  int runBlend = 0;
  auto flush = [&]() {
    if (runCount == 0) {
      return;
    }
    [enc setVertexBuffer:runBuf offset:runStart atIndex:0];
    [enc setFragmentBuffer:runBuf offset:runStart atIndex:0];
    for (int i = 0; i < 3; i++) {
      if (runTex[i] != boundTex[i]) {
        [enc setFragmentTexture:runTex[i] atIndex:i];
        boundTex[i] = runTex[i];
      }
    }
    for (int pass = 0; pass < (runBlend == 3 ? 2 : 1); pass++) {
      id<MTLRenderPipelineState> pipeline = [self pipelineForBlend:runBlend pass:pass];
      if (pipeline == nil) {
        break;
      }
      if (pipeline != boundPipeline) {
        [enc setRenderPipelineState:pipeline];
        boundPipeline = pipeline;
      }
      [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:runCount];
    }
    runCount = 0;
  };

  Xf cur{scale, 0, 0, scale, (head.bleedLeft + (float)origin.x) * scale, (head.bleedTop + (float)origin.y) * scale};
  float alpha = 1;
  struct Saved { Xf xf; float alpha; size_t clips; };
  std::vector<Saved> stack;
  std::vector<ClipU> clips;

  for (const Cmd &c : _cmds) {
    if (c.op == kPush) {
      stack.push_back({cur, alpha, clips.size()});
      alpha *= std::min(1.0f, std::max(0.0f, c.v[0]));
      cur = compose(cur, {c.v[1], c.v[2], c.v[3], c.v[4], c.v[5], c.v[6]});
      continue;
    }
    if (c.op == kPop) {
      if (!stack.empty()) {
        cur = stack.back().xf;
        alpha = stack.back().alpha;
        clips.resize(stack.back().clips);
        stack.pop_back();
      }
      continue;
    }
    const float det = cur.a * cur.d - cur.b * cur.c;
    if (c.op == kClip) {
      if (clips.size() >= (size_t)kMaxClips) {
        continue;
      }
      ClipU u;
      std::memset(&u, 0, sizeof(u));
      const float hw = std::max(0.0f, c.v[2]) * 0.5f, hh = std::max(0.0f, c.v[3]) * 0.5f;
      if (std::fabs(det) < 1e-12f || hw <= 0 || hh <= 0) {
        u.m = simd_make_float4(0, 0, 0, 0);
        u.t = simd_make_float4(1e6f, 1e6f, 1, 0);
        u.rect = simd_make_float4(0, 0, 0.001f, 0.001f);
      } else {
        u.m = simd_make_float4(cur.d / det, -cur.b / det, -cur.c / det, cur.a / det);
        u.t = simd_make_float4((-cur.d * cur.tx + cur.c * cur.ty) / det, (cur.b * cur.tx - cur.a * cur.ty) / det, std::sqrt(std::fabs(det)), 0);
        u.rect = simd_make_float4(c.v[0] + hw, c.v[1] + hh, hw, hh);
        const float lim = std::min(hw, hh);
        u.rad = simd_make_float4(std::min(lim, std::max(0.0f, c.v[4])), std::min(lim, std::max(0.0f, c.v[5])), std::min(lim, std::max(0.0f, c.v[6])), std::min(lim, std::max(0.0f, c.v[7])));
      }
      clips.push_back(u);
      continue;
    }
    if (std::fabs(det) < 1e-12f) {
      continue;
    }

    const bool hasFill = c.fill.kind != 0 && c.op != kLine;
    const bool hasStroke = c.width > 0 && c.stroke.kind != 0;
    const bool hasShadow = c.blur > 0 && c.sc[3] > 0;
    if (!hasFill && !hasStroke && !hasShadow) {
      continue;
    }
    const float k = std::sqrt(std::fabs(det));
    const float sigma = c.blur * 0.5f;
    const float hs = hasStroke ? c.width * 0.5f : 0;

    Xf shapeXf = cur;
    if (c.pathPtr != nullptr) {
      shapeXf.tx += cur.a * c.ox + cur.c * c.oy;
      shapeXf.ty += cur.b * c.ox + cur.d * c.oy;
    }
    ShapeU S;
    std::memset(&S, 0, sizeof(S));
    S.mat = simd_make_float4(cur.a, cur.b, cur.c, cur.d);
    int type = 0;
    float gx0, gy0, gx1, gy1;
    float cap = (float)c.cap;
    switch (c.op) {
      case kRRect: {
        const float w = std::max(0.0f, c.v[2]), h = std::max(0.0f, c.v[3]);
        const float lim = std::min(w, h) * 0.5f;
        S.g0 = simd_make_float4(c.v[0] + w * 0.5f, c.v[1] + h * 0.5f, w * 0.5f, h * 0.5f);
        S.g1 = simd_make_float4(std::min(lim, std::max(0.0f, c.v[4])), std::min(lim, std::max(0.0f, c.v[5])), std::min(lim, std::max(0.0f, c.v[6])), std::min(lim, std::max(0.0f, c.v[7])));
        gx0 = c.v[0]; gy0 = c.v[1]; gx1 = c.v[0] + w; gy1 = c.v[1] + h;
        if (w <= 0 || h <= 0) continue;
        break;
      }
      case kCircle: {
        const float r = std::max(0.0f, c.v[2]);
        if (r <= 0) continue;
        type = 0;
        S.g0 = simd_make_float4(c.v[0], c.v[1], r, r);
        S.g1 = simd_make_float4(r, r, r, r);
        gx0 = c.v[0] - r; gy0 = c.v[1] - r; gx1 = c.v[0] + r; gy1 = c.v[1] + r;
        break;
      }
      case kOval: {
        const float w = std::max(0.0f, c.v[2]), h = std::max(0.0f, c.v[3]);
        if (w <= 0 || h <= 0) continue;
        type = 1;
        S.g0 = simd_make_float4(c.v[0] + w * 0.5f, c.v[1] + h * 0.5f, w * 0.5f, h * 0.5f);
        gx0 = c.v[0]; gy0 = c.v[1]; gx1 = c.v[0] + w; gy1 = c.v[1] + h;
        break;
      }
      case kArc: {
        const float r = std::max(0.0f, c.v[2]);
        if (r <= 0) continue;
        type = 2;
        S.g0 = simd_make_float4(c.v[0], c.v[1], r, c.v[3] * kPi / 180.0f);
        S.g1 = simd_make_float4(c.v[4] * kPi / 180.0f, c.v[5] > 0.5f ? 1 : 0, 0, 0);
        gx0 = c.v[0] - r; gy0 = c.v[1] - r; gx1 = c.v[0] + r; gy1 = c.v[1] + r;
        break;
      }
      case kLine: {
        type = 3;
        S.g0 = simd_make_float4(c.v[0], c.v[1], c.v[2], c.v[3]);
        gx0 = std::min(c.v[0], c.v[2]); gy0 = std::min(c.v[1], c.v[3]);
        gx1 = std::max(c.v[0], c.v[2]); gy1 = std::max(c.v[1], c.v[3]);
        break;
      }
      default: {
        type = 4;
        gx0 = gy0 = 1e30f;
        gx1 = gy1 = -1e30f;
        break;
      }
    }
    const float margin = 1.5f / k;
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    auto grow = [&](float x0, float y0, float x1, float y1) {
      bx0 = std::min(bx0, x0); by0 = std::min(by0, y0);
      bx1 = std::max(bx1, x1); by1 = std::max(by1, y1);
    };
    const Mask *mf = nullptr, *ms = nullptr, *msh = nullptr;
    if (type == 4) {
      const float dens = k;
      if (hasFill) {
        mf = [self maskFor:c frame:f layer:0 density:dens];
        S.mr0 = simd_make_float4(mf->rect[0], mf->rect[1], mf->rect[2], mf->rect[3]);
        grow(mf->rect[0], mf->rect[1], mf->rect[0] + mf->rect[2], mf->rect[1] + mf->rect[3]);
      }
      if (hasStroke) {
        ms = [self maskFor:c frame:f layer:1 density:dens];
        S.mr1 = simd_make_float4(ms->rect[0], ms->rect[1], ms->rect[2], ms->rect[3]);
        grow(ms->rect[0], ms->rect[1], ms->rect[0] + ms->rect[2], ms->rect[1] + ms->rect[3]);
      }
      if (hasShadow) {
        msh = [self maskFor:c frame:f layer:2 density:dens];
        S.mr2 = simd_make_float4(msh->rect[0], msh->rect[1], msh->rect[2], msh->rect[3]);
        grow(msh->rect[0] + c.dx, msh->rect[1] + c.dy, msh->rect[0] + msh->rect[2] + c.dx, msh->rect[1] + msh->rect[3] + c.dy);
      }
    } else {
      if (hasFill) grow(gx0 - margin, gy0 - margin, gx1 + margin, gy1 + margin);
      if (hasStroke) grow(gx0 - hs * 1.5f - margin, gy0 - hs * 1.5f - margin, gx1 + hs * 1.5f + margin, gy1 + hs * 1.5f + margin);
      if (hasShadow) {
        const float e = 3.2f * sigma + hs * 1.5f + margin;
        grow(gx0 + c.dx - e, gy0 + c.dy - e, gx1 + c.dx + e, gy1 + c.dy + e);
      }
    }
    if (bx0 > bx1 || by0 > by1) {
      continue;
    }
    const float px[4] = {shapeXf.a * bx0 + shapeXf.c * by0 + shapeXf.tx, shapeXf.a * bx1 + shapeXf.c * by0 + shapeXf.tx, shapeXf.a * bx0 + shapeXf.c * by1 + shapeXf.tx, shapeXf.a * bx1 + shapeXf.c * by1 + shapeXf.tx};
    const float py[4] = {shapeXf.b * bx0 + shapeXf.d * by0 + shapeXf.ty, shapeXf.b * bx1 + shapeXf.d * by0 + shapeXf.ty, shapeXf.b * bx0 + shapeXf.d * by1 + shapeXf.ty, shapeXf.b * bx1 + shapeXf.d * by1 + shapeXf.ty};
    if (*std::max_element(px, px + 4) < 0 || *std::min_element(px, px + 4) > vw || *std::max_element(py, py + 4) < 0 || *std::min_element(py, py + 4) > vh) {
      continue;
    }

    S.trn = simd_make_float4(shapeXf.tx, shapeXf.ty, k, (float)type);
    S.misc = simd_make_float4(std::min(1.0f, std::max(0.0f, c.opacity * alpha)), (float)c.blend, hasStroke ? c.width : 0, cap);
    S.shd = simd_make_float4(c.dx, c.dy, sigma, hasShadow ? 1.0f : 0.0f);
    S.shc = simd_make_float4(c.sc[0], c.sc[1], c.sc[2], c.sc[3]);
    S.flags = simd_make_float4(hasFill ? 1.0f : 0.0f, hasStroke ? 1.0f : 0.0f, (float)clips.size(), (!hasFill && hasStroke) ? 1.0f : 0.0f);
    S.box = simd_make_float4(bx0, by0, bx1, by1);
    S.vp = simd_make_float4(vw, vh, 0, 0);
    if (hasFill) S.fill = makePaint(c.fill);
    if (hasStroke) S.stroke = makePaint(c.stroke);
    for (size_t i = 0; i < clips.size(); i++) S.clips[i] = clips[i];

    id<MTLTexture> t0 = mf != nullptr ? mf->tex : _dummy;
    id<MTLTexture> t1 = ms != nullptr ? ms->tex : _dummy;
    id<MTLTexture> t2 = msh != nullptr ? msh->tex : _dummy;
    // Shapes with the same blend and textures go out as one instanced draw; a two-pass blend is never batched.
    if (runCount > 0 && (c.blend != runBlend || c.blend == 3 || t0 != runTex[0] || t1 != runTex[1] || t2 != runTex[2] || ubUsed + kSlot > kChunk)) {
      flush();
    }
    if (ub == nil || ubUsed + kSlot > kChunk) {
      ub = _uniformPool.count > 0 ? _uniformPool.lastObject : [_device newBufferWithLength:kChunk options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
      if (_uniformPool.count > 0) {
        [_uniformPool removeLastObject];
      }
      [usedBuffers addObject:ub];
      ubUsed = 0;
    }
    std::memcpy((uint8_t *)ub.contents + ubUsed, &S, sizeof(S));
    if (runCount == 0) {
      runBuf = ub;
      runStart = ubUsed;
      runBlend = c.blend;
      runTex[0] = t0;
      runTex[1] = t1;
      runTex[2] = t2;
    }
    runCount++;
    ubUsed += kSlot;
  }
  flush();
  [enc endEncoding];
  if (usedBuffers.count > 0) {
    [cb addCompletedHandler:^(id<MTLCommandBuffer>) {
      std::lock_guard<std::mutex> guard(self->_lock);
      for (id<MTLBuffer> b in usedBuffers) {
        if (self->_uniformPool.count < 12) {
          [self->_uniformPool addObject:b];
        }
      }
    }];
  }
  return YES;
}

@end
