cbuffer Params
{
    float4 P_outRect : packoffset(c0);
    float2 P_outSize : packoffset(c1);
    float2 P_srcSize : packoffset(c1.z);
    float2 P_texSize : packoffset(c2);
    float P_scanStrength : packoffset(c2.z);
    float P_beamMin : packoffset(c2.w);
    float P_beamMax : packoffset(c3);
    float P_maskStrength : packoffset(c3.y);
    float P_maskHighlights : packoffset(c3.z);
    float P_blur : packoffset(c3.w);
    float P_glow : packoffset(c4);
    float P_brightness : packoffset(c4.y);
    float P_curve : packoffset(c4.z);
    int P_maskType : packoffset(c4.w);
    int P_maskSize : packoffset(c5);
    int P_decimateX : packoffset(c5.y);
    int P_encodeSrgb : packoffset(c5.z);
    float P_convergence : packoffset(c5.w);
    float P_bezelSize : packoffset(c6);
    float P_bezelReflect : packoffset(c6.y);
    float P_bezelGlow : packoffset(c6.z);
    int P_curveType : packoffset(c6.w);
    int P_bezelStyle : packoffset(c7);
    int P_bezelExtended : packoffset(c7.y);
    int P_transpose : packoffset(c7.z);
    float P_ditherStep : packoffset(c7.w);
};

Texture2D<float4> uSignal : register(t0);
SamplerState _uSignal_sampler : register(s0);

static float4 gl_FragCoord;
static float2 vUv;
static float4 outColor;

struct SPIRV_Cross_Input
{
    float2 vUv : TEXCOORD0;
    float4 gl_FragCoord : SV_Position;
};

struct SPIRV_Cross_Output
{
    float4 outColor : SV_Target0;
};

float2 warp(float2 p)
{
    float2 cc = (p * 2.0f) - 1.0f.xx;
    if (P_curveType == 1)
    {
        cc *= float2(1.0f + (((cc.x * cc.x) * P_curve) / 24.0f), 1.0f + (((cc.x * cc.x) * P_curve) / 12.0f));
    }
    else
    {
        cc *= float2(1.0f + (((cc.y * cc.y) * P_curve) / 16.0f), 1.0f + (((cc.x * cc.x) * P_curve) / 12.0f));
    }
    return (cc * 0.5f) + 0.5f.xx;
}

int bezelKind()
{
    return P_bezelStyle & 15;
}

float4 bezelShape(int style)
{
    if (style == 2)
    {
        return float4(0.01200000010430812835693359375f, 0.180000007152557373046875f, 0.001599999959580600261688232421875f, 0.1500000059604644775390625f);
    }
    if (style == 3)
    {
        return float4(0.0199999995529651641845703125f, 0.4000000059604644775390625f, 0.00200000009499490261077880859375f, 0.300000011920928955078125f);
    }
    if (style == 4)
    {
        return float4(0.070000000298023223876953125f, 0.449999988079071044921875f, 0.0030000000260770320892333984375f, 0.60000002384185791015625f);
    }
    return float4(0.0350000001490116119384765625f, 0.3499999940395355224609375f, 0.0024999999441206455230712890625f, 0.25f);
}

float roundRect(float2 q, float2 b, float r)
{
    float2 d = abs(q) - (b - r.xx);
    return (length(max(d, 0.0f.xx)) + min(max(d.x, d.y), 0.0f)) - r;
}

float3 fetch(float x, float _line)
{
    float2 t = float2(clamp(x, 0.5f, P_srcSize.x - 0.5f), _line + 0.5f);
    return uSignal.SampleLevel(_uSignal_sampler, t / P_texSize, 0.0f).xyz;
}

float spotSigma(float3 c)
{
    float lineToPixel = (P_outRect.w / P_srcSize.y) / (P_outRect.z / P_srcSize.x);
    float s = lerp(P_beamMin, P_beamMax, clamp(max(max(c.x, c.y), c.z), 0.0f, 1.0f)) * lineToPixel;
    if (P_decimateX != 0)
    {
        s *= 0.60000002384185791015625f;
    }
    return clamp(sqrt((s * s) + (0.5f * P_blur)), 0.039999999105930328369140625f, 0.60000002384185791015625f);
}

float spotCdf(float t)
{
    return smoothstep(-1.0f, 1.0f, t);
}

float3 lineColor(float _line, float u)
{
    float x = u * P_srcSize.x;
    float j0 = floor(x - 0.5f) - 1.0f;
    float3 sum = 0.0f.xxx;
    for (int k = 0; k < 4; k++)
    {
        float j = j0 + float(k);
        float param = j + 0.5f;
        float param_1 = _line;
        float3 c = fetch(param, param_1);
        float3 param_2 = c;
        float kk = 0.447213590145111083984375f / spotSigma(param_2);
        float param_3 = ((j + 1.0f) - x) * kk;
        float param_4 = (j - x) * kk;
        sum += (c * (spotCdf(param_3) - spotCdf(param_4)));
    }
    return sum;
}

float3 erf3(float3 x)
{
    float3 s = sign(x);
    float3 a = abs(x);
    float3 t = 1.0f.xxx / (1.0f.xxx + (a * 0.3275910913944244384765625f));
    float3 y = 1.0f.xxx - ((((((((((t * 1.0614054203033447265625f) - 1.45315206050872802734375f.xxx) * t) + 1.42141377925872802734375f.xxx) * t) - 0.284496724605560302734375f.xxx) * t) + 0.254829585552215576171875f.xxx) * t) * exp((-a) * a));
    return s * y;
}

float3 beam(float3 c, float d, float h)
{
    float3 sigma = lerp(P_beamMin.xxx, P_beamMax.xxx, clamp(c, 0.0f.xxx, 1.0f.xxx));
    float3 k = 1.0f.xxx / (sigma * 1.41421353816986083984375f);
    float3 param = k * (d + h);
    float3 param_1 = k * (d - h);
    return (c * (erf3(param) - erf3(param_1))) / (4.0f * h).xxx;
}

float3 scanAt(inout float2 p, float h)
{
    p = clamp(p, 0.0f.xx, 1.0f.xx);
    float u = p.x;
    float ys = p.y * P_srcSize.y;
    float li = floor(ys);
    float f = (ys - li) - 0.5f;
    float param = li;
    float param_1 = u;
    float3 base = lineColor(param, param_1);
    float3 scan = 0.0f.xxx;
    float3 _1134;
    for (int k = -1; k <= 1; k++)
    {
        float _line = li + float(k);
        bool _1118 = _line < 0.0f;
        bool _1127;
        if (!_1118)
        {
            _1127 = _line > (P_srcSize.y - 1.0f);
        }
        else
        {
            _1127 = _1118;
        }
        if (_1127)
        {
            continue;
        }
        if (k == 0)
        {
            _1134 = base;
        }
        else
        {
            float param_2 = _line;
            float param_3 = u;
            _1134 = lineColor(param_2, param_3);
        }
        float3 c = _1134;
        float3 param_4 = c;
        float param_5 = f - float(k);
        float param_6 = h;
        scan += beam(param_4, param_5, param_6);
    }
    return lerp(base, scan, P_scanStrength.xxx);
}

bool hdrOut()
{
    return P_encodeSrgb >= 2;
}

float headroom()
{
    float _148;
    if (hdrOut())
    {
        _148 = max(P_ditherStep, 1.0f);
    }
    else
    {
        _148 = 1.0f;
    }
    return _148;
}

float3 stripes(int i, int w)
{
    if (w == 2)
    {
        bool3 _664 = (i == 0).xxx;
        return float3(_664.x ? float3(1.0f, 0.0f, 1.0f).x : float3(0.0f, 1.0f, 0.0f).x, _664.y ? float3(1.0f, 0.0f, 1.0f).y : float3(0.0f, 1.0f, 0.0f).y, _664.z ? float3(1.0f, 0.0f, 1.0f).z : float3(0.0f, 1.0f, 0.0f).z);
    }
    if (w == 3)
    {
        return float3(float(i == 0), float(i == 1), float(i == 2));
    }
    if (w == 4)
    {
        float3 _688;
        if (i == 0)
        {
            _688 = float3(1.0f, 0.0f, 0.0f);
        }
        else
        {
            float3 _695;
            if (i == 1)
            {
                _695 = float3(1.0f, 1.0f, 0.0f);
            }
            else
            {
                bool3 _704 = (i == 2).xxx;
                _695 = float3(_704.x ? float3(0.0f, 1.0f, 1.0f).x : float3(0.0f, 0.0f, 1.0f).x, _704.y ? float3(0.0f, 1.0f, 1.0f).y : float3(0.0f, 0.0f, 1.0f).y, _704.z ? float3(0.0f, 1.0f, 1.0f).z : float3(0.0f, 0.0f, 1.0f).z);
            }
            _688 = _695;
        }
        return _688;
    }
    return float3(float(i < 2), float((i >= 2) && (i < 4)), float(i >= 4));
}

float3 maskPattern(int2 px, inout float average)
{
    int w = P_maskSize & 15;
    bool bgr = (P_maskSize & 16) != 0;
    int x = px.x;
    int y = px.y;
    average = ((w == 2) || (w == 4)) ? 0.5f : 0.3333333432674407958984375f;
    if (P_maskType == 3)
    {
        int dh = (w <= 3) ? 1 : 2;
        x += (((y / dh) & 1) * (w / 2));
    }
    int i = x % w;
    if (bgr)
    {
        i = (w - 1) - i;
    }
    int param = i;
    int param_1 = w;
    float3 m = stripes(param, param_1);
    if (P_maskType == 2)
    {
        int hh = max(4, (w + 1));
        int off = ((x / w) & 1) * (hh / 2);
        if (((y + off) % hh) == (hh - 1))
        {
            m = 0.0f.xxx;
        }
        average *= (float(hh - 1) / float(hh));
    }
    return m;
}

float3 blurAt(float2 cellPos, float scale)
{
    float3 sum = 0.0f.xxx;
    float wsum = 0.0f;
    for (int j = 0; j < 4; j++)
    {
        for (int i = 0; i < 4; i++)
        {
            float2 off = float2(float((i * 2) - 3), float((j * 2) - 3));
            float w = exp((-dot(off, off)) / 12.0f);
            float2 t = clamp(cellPos + (off * scale), 0.5f.xx, P_srcSize - 0.5f.xx);
            sum += (uSignal.SampleLevel(_uSignal_sampler, t / P_texSize, 0.0f).xyz * w);
            wsum += w;
        }
    }
    return sum / wsum.xxx;
}

float3 toEncoded(inout float3 c)
{
    if (hdrOut())
    {
        c = max(c, 0.0f.xxx);
        float3 _177 = (pow(c, 0.4166666567325592041015625f.xxx) * 1.05499994754791259765625f) - 0.054999999701976776123046875f.xxx;
        float3 _180 = c * 12.9200000762939453125f;
        bool3 _185 = bool3(c.x <= 0.003130800090730190277099609375f.xxx.x, c.y <= 0.003130800090730190277099609375f.xxx.y, c.z <= 0.003130800090730190277099609375f.xxx.z);
        float3 e = float3(_185.x ? _180.x : _177.x, _185.y ? _180.y : _177.y, _185.z ? _180.z : _177.z);
        return pow(e, 2.2000000476837158203125f.xxx) * (float(P_encodeSrgb - 2) / 80.0f);
    }
    if (P_encodeSrgb == 0)
    {
        return c;
    }
    float3 lo = c * 12.9200000762939453125f;
    float3 hi = (pow(c, 0.4166666567325592041015625f.xxx) * 1.05499994754791259765625f) - 0.054999999701976776123046875f.xxx;
    bool3 _219 = bool3(c.x <= 0.003130800090730190277099609375f.xxx.x, c.y <= 0.003130800090730190277099609375f.xxx.y, c.z <= 0.003130800090730190277099609375f.xxx.z);
    return float3(_219.x ? lo.x : hi.x, _219.y ? lo.y : hi.y, _219.z ? lo.z : hi.z);
}

float pixelHash(float2 p)
{
    float3 q = frac(p.xyx * 0.103100001811981201171875f);
    q += dot(q, q.yzx + 33.3300018310546875f.xxx).xxx;
    return frac((q.x + q.y) * q.z);
}

float3 reflBlurAt(float2 cellPos, float scale, float2 px)
{
    float sigma = 2.4500000476837158203125f * scale;
    float R = 2.0f * sigma;
    float2 param = px;
    float a0 = 6.283185482025146484375f * pixelHash(param);
    float3 sum = 0.0f.xxx;
    float wsum = 0.0f;
    for (int i = 0; i < 32; i++)
    {
        float r = R * sqrt((float(i) + 0.5f) / 32.0f);
        float a = a0 + (float(i) * 2.3999631404876708984375f);
        float2 off = float2(cos(a), sin(a)) * r;
        float w = exp(((-0.5f) * dot(off, off)) / (sigma * sigma));
        float2 t = clamp(cellPos + off, 0.5f.xx, P_srcSize - 0.5f.xx);
        sum += (uSignal.SampleLevel(_uSignal_sampler, t / P_texSize, 0.0f).xyz * w);
        wsum += w;
    }
    return sum / wsum.xxx;
}

float bezelGray()
{
    return float((P_bezelStyle >> 4) & 1);
}

float3 bezelAt(float2 rel, float dOpen, float dPic, float4 shape, float2 px, out float cover)
{
    float2 half_ = P_outRect.zw * 0.5f;
    float T = P_bezelSize;
    float tubeR = max(shape.x * P_outRect.w, (0.0599999986588954925537109375f * P_curve) * P_outRect.w);
    float2 param = rel;
    float2 param_1 = half_ + T.xx;
    float param_2 = tubeR + (shape.w * T);
    float dOuter = roundRect(param, param_1, param_2);
    float _1260;
    if (P_bezelExtended != 0)
    {
        _1260 = 1.0f;
    }
    else
    {
        _1260 = clamp(0.5f - dOuter, 0.0f, 1.0f);
    }
    cover = _1260;
    float2 toCell = P_srcSize / P_outRect.zw;
    float2 param_3 = (clamp(rel, -half_, half_) + half_) * toCell;
    float param_4 = 2.0f;
    float3 edgeLight = blurAt(param_3, param_4) * P_brightness;
    float3 col = (edgeLight * (P_bezelGlow * 0.25f)) * exp((-max(dPic, 0.0f)) / (0.01200000010430812835693359375f * P_outRect.w));
    float onBezel = clamp(dOpen + 0.5f, 0.0f, 1.0f);
    if (onBezel <= 0.0f)
    {
        return col;
    }
    float t = clamp(dOpen / T, 0.0f, 1.0f);
    float2 o = max(abs(rel) - half_, 0.0f.xx);
    float2 m = rel;
    if (o.x > 0.0f)
    {
        m.x = sign(rel.x) * max(half_.x - (1.60000002384185791015625f * o.x), -half_.x);
    }
    if (o.y > 0.0f)
    {
        m.y = sign(rel.y) * max(half_.y - (1.60000002384185791015625f * o.y), -half_.y);
    }
    float spreadCells = 1.5f + ((0.800000011920928955078125f * length(o)) * toCell.y);
    float2 param_5 = (m + half_) * toCell;
    float param_6 = clamp(spreadCells, 2.0f, 3.0f);
    float2 param_7 = px;
    float3 refl = reflBlurAt(param_5, param_6, param_7) * P_brightness;
    float bevel = 1.0f - smoothstep(shape.y * 0.60000002384185791015625f, shape.y, t);
    float k = (P_bezelReflect * lerp(0.00999999977648258209228515625f, 0.0599999986588954925537109375f, bevel)) * exp((-max(0.0f, dOpen - (shape.y * T))) / (0.300000011920928955078125f * T));
    float corner = smoothstep(0.0f, 0.3499999940395355224609375f * T, min(o.x, o.y));
    k *= (1.0f - (0.550000011920928955078125f * corner));
    float gray = bezelGray();
    float band = (1.0f - smoothstep(0.20000000298023223876953125f, 0.449999988079071044921875f, t)) * (1.0f - smoothstep(0.0040000001899898052215576171875f, 0.00999999977648258209228515625f, dOpen / P_outRect.w));
    float lit = lerp(band, 1.0f, gray);
    float3 b = (shape.z * gray).xxx + ((((edgeLight * (0.01200000010430812835693359375f * gray)) * exp((-dOpen) / (0.4000000059604644775390625f * T))) + (refl * k)) * lit);
    float seam = ((1.0f - smoothstep(0.0f, 1.5f, abs(o.x - o.y))) * smoothstep(0.5f, 1.5f, min(o.x, o.y))) * bevel;
    b += ((refl * ((seam * 0.0599999986588954925537109375f) * P_bezelReflect)) * lit);
    bool _1517 = bezelKind() == 2;
    bool _1523;
    if (_1517)
    {
        _1523 = o.x <= 0.0f;
    }
    else
    {
        _1523 = _1517;
    }
    if (_1523)
    {
        b += (edgeLight * ((smoothstep(0.5f, 1.5f, o.y) - smoothstep(2.0f, 3.5f, o.y)) * 0.07999999821186065673828125f));
    }
    if (P_bezelExtended == 0)
    {
        b += ((shape.z.xxx + (edgeLight * 0.006000000052154064178466796875f)) * ((smoothstep(-3.0f, -1.0f, dOuter) - smoothstep(-1.0f, 0.0f, dOuter)) * gray));
    }
    return lerp(col, b, onBezel.xxx);
}

float ditherNoise(float2 px)
{
    float2 param = px;
    float2 param_1 = px + float2(57.0f, 113.0f);
    return (pixelHash(param) + pixelHash(param_1)) - 1.0f;
}

float3 dither(float3 enc, float2 px)
{
    float3 room = clamp(min(enc, 1.0f.xxx - enc) / P_ditherStep.xxx, 0.0f.xxx, 1.0f.xxx);
    float2 param = px;
    return enc + (room * (ditherNoise(param) * P_ditherStep));
}

float3 srgbEncode(float3 c)
{
    float3 lo = c * 12.9200000762939453125f;
    float3 hi = (pow(c, 0.4166666567325592041015625f.xxx) * 1.05499994754791259765625f) - 0.054999999701976776123046875f.xxx;
    bool3 _235 = bool3(c.x <= 0.003130800090730190277099609375f.xxx.x, c.y <= 0.003130800090730190277099609375f.xxx.y, c.z <= 0.003130800090730190277099609375f.xxx.z);
    return float3(_235.x ? lo.x : hi.x, _235.y ? lo.y : hi.y, _235.z ? lo.z : hi.z);
}

float3 srgbDecode(float3 c)
{
    float3 lo = c / 12.9200000762939453125f.xxx;
    float3 hi = pow((c + 0.054999999701976776123046875f.xxx) / 1.05499994754791259765625f.xxx, 2.400000095367431640625f.xxx);
    bool3 _257 = bool3(c.x <= 0.040449999272823333740234375f.xxx.x, c.y <= 0.040449999272823333740234375f.xxx.y, c.z <= 0.040449999272823333740234375f.xxx.z);
    return float3(_257.x ? lo.x : hi.x, _257.y ? lo.y : hi.y, _257.z ? lo.z : hi.z);
}

float3 pqEncode(float3 nits)
{
    float3 y = pow(clamp(nits / 10000.0f.xxx, 0.0f.xxx, 1.0f.xxx), 0.1593017578125f.xxx);
    return pow((0.8359375f.xxx + (y * 18.8515625f)) / (1.0f.xxx + (y * 18.6875f)), 78.84375f.xxx);
}

float3 pqDecode(float3 e)
{
    float3 p = pow(clamp(e, 0.0f.xxx, 1.0f.xxx), 0.0126833133399486541748046875f.xxx);
    return pow(max(p - 0.8359375f.xxx, 0.0f.xxx) / (18.8515625f.xxx - (p * 18.6875f)), 6.277394771575927734375f.xxx) * 10000.0f;
}

float3 ditherHdr(float3 scrgb, float2 px)
{
    float3 param = max(scrgb, 0.0f.xxx) * 80.0f;
    float3 e = pqEncode(param);
    float3 room = clamp(min(e, 1.0f.xxx - e) / 0.000977517105638980865478515625f.xxx, 0.0f.xxx, 1.0f.xxx);
    float2 param_1 = px;
    float3 param_2 = e + (room * (ditherNoise(param_1) * 0.000977517105638980865478515625f));
    return pqDecode(param_2) / 80.0f.xxx;
}

void frag_main()
{
    float2 _1575;
    if (P_transpose != 0)
    {
        _1575 = vUv.yx;
    }
    else
    {
        _1575 = vUv;
    }
    float2 uv = _1575;
    float2 _1589;
    if (P_transpose != 0)
    {
        _1589 = gl_FragCoord.yx;
    }
    else
    {
        _1589 = gl_FragCoord.xy;
    }
    float2 frag = _1589;
    float2 s = uv * P_outSize;
    float2 param = (s - P_outRect.xy) / P_outRect.zw;
    float2 p = warp(param);
    float ys = p.y * P_srcSize.y;
    float h = 0.5f * max(P_srcSize.y / P_outRect.w, length(float2(ddx(ys), ddy(ys))));
    float radius = (((P_curveType == 1) ? 0.02999999932944774627685546875f : 0.0599999986588954925537109375f) * P_curve) * P_outRect.w;
    float2 q = (abs(p - 0.5f.xx) * P_outRect.zw) - ((P_outRect.zw * 0.5f) - radius.xx);
    float edgeDist = (length(max(q, 0.0f.xx)) + min(max(q.x, q.y), 0.0f)) - radius;
    float inside = clamp(0.5f - edgeDist, 0.0f, 1.0f);
    float2 rel = (s - P_outRect.xy) - (P_outRect.zw * 0.5f);
    int param_1 = bezelKind();
    float4 shape = bezelShape(param_1);
    float dOpen = 0.0f;
    if (bezelKind() != 0)
    {
        float2 param_2 = rel;
        float2 param_3 = P_outRect.zw * 0.5f;
        float param_4 = max(shape.x * P_outRect.w, radius);
        dOpen = roundRect(param_2, param_3, param_4);
        inside = min(inside, clamp(0.5f - dOpen, 0.0f, 1.0f));
    }
    float3 outEnc = 0.0f.xxx;
    if (inside > 0.0f)
    {
        float2 param_5 = p;
        float param_6 = h;
        float3 _1734 = scanAt(param_5, param_6);
        float3 col = _1734;
        if (P_convergence > 0.0f)
        {
            float2 cc = (p * 2.0f) - 1.0f.xx;
            float2 off = ((cc * (P_convergence * 0.375f)) * dot(cc, cc)) / P_srcSize;
            float2 param_7 = p + off;
            float param_8 = h;
            float3 _1766 = scanAt(param_7, param_8);
            col.x = _1766.x;
            float2 param_9 = p - off;
            float param_10 = h;
            float3 _1775 = scanAt(param_9, param_10);
            col.z = _1775.z;
        }
        float u = clamp(p.x, 0.0f, 1.0f);
        float top = P_brightness;
        float H = headroom();
        bool _1789 = P_maskType != 0;
        bool _1796;
        if (_1789)
        {
            _1796 = P_maskStrength > 0.0f;
        }
        else
        {
            _1796 = _1789;
        }
        if (_1796)
        {
            int2 param_11 = int2(floor(frag) - floor(P_outRect.xy)) + int2(5040, 5040);
            float param_12;
            float3 _1814 = maskPattern(param_11, param_12);
            float avg = param_12;
            float3 m = _1814;
            float3 sFit = min(P_maskStrength.xxx, max(0.0f.xxx, (1.0f.xxx - (col / H.xxx)) / max(9.9999997473787516355514526367188e-05f, 1.0f - avg).xxx));
            float3 s2 = lerp(sFit, P_maskStrength.xxx, P_maskHighlights.xxx);
            col *= (lerp(1.0f.xxx, m, s2) / ((1.0f.xxx - s2) + (s2 * avg)));
            float sHigh = P_maskStrength * P_maskHighlights;
            top *= (1.0f / ((1.0f - sHigh) + (sHigh * avg)));
        }
        if (P_glow > 0.0f)
        {
            float2 param_13 = float2(u, clamp(p.y, 0.0f, 1.0f)) * P_srcSize;
            float param_14 = 1.0f;
            col = lerp(col, blurAt(param_13, param_14), P_glow.xxx);
        }
        col *= P_brightness;
        float peak = max(max(col.x, col.y), col.z);
        float knee = 0.699999988079071044921875f * H;
        if ((top > (H * 1.00010001659393310546875f)) && (peak > knee))
        {
            float n = (top - knee) / (H - knee);
            float t = clamp((peak - knee) / (top - knee), 0.0f, 1.0f);
            col *= ((knee + ((H - knee) * (1.0f - pow(1.0f - t, n)))) / peak);
        }
        float3 param_15 = clamp(col, 0.0f.xxx, H.xxx);
        float3 _1961 = toEncoded(param_15);
        outEnc = _1961 * inside;
    }
    if ((bezelKind() != 0) && (inside < 1.0f))
    {
        float2 param_16 = rel;
        float param_17 = dOpen;
        float param_18 = edgeDist;
        float4 param_19 = shape;
        float2 param_20 = frag;
        float param_21;
        float3 _1984 = bezelAt(param_16, param_17, param_18, param_19, param_20, param_21);
        float cover = param_21;
        float3 b = _1984;
        float3 param_22 = clamp(b, 0.0f.xxx, 1.0f.xxx);
        float3 _1991 = toEncoded(param_22);
        outEnc += ((_1991 * (1.0f - inside)) * cover);
    }
    bool _2001 = P_ditherStep > 0.0f;
    bool _2006;
    if (_2001)
    {
        _2006 = !hdrOut();
    }
    else
    {
        _2006 = _2001;
    }
    if (_2006)
    {
        if (P_encodeSrgb != 0)
        {
            float3 param_23 = outEnc;
            float2 param_24 = frag;
            outEnc = dither(param_23, param_24);
        }
        else
        {
            float3 param_25 = clamp(outEnc, 0.0f.xxx, 1.0f.xxx);
            float3 param_26 = srgbEncode(param_25);
            float2 param_27 = frag;
            float3 param_28 = dither(param_26, param_27);
            outEnc = srgbDecode(param_28);
        }
    }
    if (hdrOut())
    {
        float3 param_29 = outEnc;
        float2 param_30 = frag;
        outEnc = ditherHdr(param_29, param_30);
    }
    outColor = float4(outEnc, 1.0f);
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    gl_FragCoord = stage_input.gl_FragCoord;
    gl_FragCoord.w = 1.0 / gl_FragCoord.w;
    vUv = stage_input.vUv;
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.outColor = outColor;
    return stage_output;
}
