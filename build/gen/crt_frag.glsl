#version 330

layout(std140) uniform Params
{
    vec4 outRect;
    vec2 outSize;
    vec2 srcSize;
    vec2 texSize;
    float scanStrength;
    float beamMin;
    float beamMax;
    float maskStrength;
    float maskHighlights;
    float blur;
    float glow;
    float brightness;
    float curve;
    int maskType;
    int maskSize;
    int decimateX;
    int encodeSrgb;
    float convergence;
    float bezelSize;
    float bezelReflect;
    float bezelGlow;
    int curveType;
    int bezelStyle;
    int bezelExtended;
    int _transpose;
    float ditherStep;
} P;

uniform sampler2D uSignal;

in vec2 vUv;
layout(location = 0) out vec4 outColor;

vec2 warp(vec2 p)
{
    vec2 cc = (p * 2.0) - vec2(1.0);
    if (P.curveType == 1)
    {
        cc *= vec2(1.0 + (((cc.x * cc.x) * P.curve) / 24.0), 1.0 + (((cc.x * cc.x) * P.curve) / 12.0));
    }
    else
    {
        cc *= vec2(1.0 + (((cc.y * cc.y) * P.curve) / 16.0), 1.0 + (((cc.x * cc.x) * P.curve) / 12.0));
    }
    return (cc * 0.5) + vec2(0.5);
}

int bezelKind()
{
    return P.bezelStyle & 15;
}

vec4 bezelShape(int style)
{
    if (style == 2)
    {
        return vec4(0.01200000010430812835693359375, 0.180000007152557373046875, 0.001599999959580600261688232421875, 0.1500000059604644775390625);
    }
    if (style == 3)
    {
        return vec4(0.0199999995529651641845703125, 0.4000000059604644775390625, 0.00200000009499490261077880859375, 0.300000011920928955078125);
    }
    if (style == 4)
    {
        return vec4(0.070000000298023223876953125, 0.449999988079071044921875, 0.0030000000260770320892333984375, 0.60000002384185791015625);
    }
    return vec4(0.0350000001490116119384765625, 0.3499999940395355224609375, 0.0024999999441206455230712890625, 0.25);
}

float roundRect(vec2 q, vec2 b, float r)
{
    vec2 d = abs(q) - (b - vec2(r));
    return (length(max(d, vec2(0.0))) + min(max(d.x, d.y), 0.0)) - r;
}

vec3 fetch(float x, float line)
{
    vec2 t = vec2(clamp(x, 0.5, P.srcSize.x - 0.5), line + 0.5);
    return textureLod(uSignal, t / P.texSize, 0.0).xyz;
}

float spotSigma(vec3 c)
{
    float lineToPixel = (P.outRect.w / P.srcSize.y) / (P.outRect.z / P.srcSize.x);
    float s = mix(P.beamMin, P.beamMax, clamp(max(max(c.x, c.y), c.z), 0.0, 1.0)) * lineToPixel;
    if (P.decimateX != 0)
    {
        s *= 0.60000002384185791015625;
    }
    return clamp(sqrt((s * s) + (0.5 * P.blur)), 0.039999999105930328369140625, 0.60000002384185791015625);
}

float spotCdf(float t)
{
    return smoothstep(-1.0, 1.0, t);
}

vec3 lineColor(float line, float u)
{
    float x = u * P.srcSize.x;
    float j0 = floor(x - 0.5) - 1.0;
    vec3 sum = vec3(0.0);
    for (int k = 0; k < 4; k++)
    {
        float j = j0 + float(k);
        float param = j + 0.5;
        float param_1 = line;
        vec3 c = fetch(param, param_1);
        vec3 param_2 = c;
        float kk = 0.447213590145111083984375 / spotSigma(param_2);
        float param_3 = ((j + 1.0) - x) * kk;
        float param_4 = (j - x) * kk;
        sum += (c * (spotCdf(param_3) - spotCdf(param_4)));
    }
    return sum;
}

vec3 erf3(vec3 x)
{
    vec3 s = sign(x);
    vec3 a = abs(x);
    vec3 t = vec3(1.0) / (vec3(1.0) + (a * 0.3275910913944244384765625));
    vec3 y = vec3(1.0) - ((((((((((t * 1.0614054203033447265625) - vec3(1.45315206050872802734375)) * t) + vec3(1.42141377925872802734375)) * t) - vec3(0.284496724605560302734375)) * t) + vec3(0.254829585552215576171875)) * t) * exp((-a) * a));
    return s * y;
}

vec3 beam(vec3 c, float d, float h)
{
    vec3 sigma = mix(vec3(P.beamMin), vec3(P.beamMax), clamp(c, vec3(0.0), vec3(1.0)));
    vec3 k = vec3(1.0) / (sigma * 1.41421353816986083984375);
    vec3 param = k * (d + h);
    vec3 param_1 = k * (d - h);
    return (c * (erf3(param) - erf3(param_1))) / vec3(4.0 * h);
}

vec3 scanAt(inout vec2 p, float h)
{
    p = clamp(p, vec2(0.0), vec2(1.0));
    float u = p.x;
    float ys = p.y * P.srcSize.y;
    float li = floor(ys);
    float f = (ys - li) - 0.5;
    float param = li;
    float param_1 = u;
    vec3 base = lineColor(param, param_1);
    vec3 scan = vec3(0.0);
    vec3 _1134;
    for (int k = -1; k <= 1; k++)
    {
        float line = li + float(k);
        bool _1118 = line < 0.0;
        bool _1127;
        if (!_1118)
        {
            _1127 = line > (P.srcSize.y - 1.0);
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
            float param_2 = line;
            float param_3 = u;
            _1134 = lineColor(param_2, param_3);
        }
        vec3 c = _1134;
        vec3 param_4 = c;
        float param_5 = f - float(k);
        float param_6 = h;
        scan += beam(param_4, param_5, param_6);
    }
    return mix(base, scan, vec3(P.scanStrength));
}

bool hdrOut()
{
    return P.encodeSrgb >= 2;
}

float headroom()
{
    float _148;
    if (hdrOut())
    {
        _148 = max(P.ditherStep, 1.0);
    }
    else
    {
        _148 = 1.0;
    }
    return _148;
}

vec3 stripes(int i, int w)
{
    if (w == 2)
    {
        bvec3 _664 = bvec3(i == 0);
        return vec3(_664.x ? vec3(1.0, 0.0, 1.0).x : vec3(0.0, 1.0, 0.0).x, _664.y ? vec3(1.0, 0.0, 1.0).y : vec3(0.0, 1.0, 0.0).y, _664.z ? vec3(1.0, 0.0, 1.0).z : vec3(0.0, 1.0, 0.0).z);
    }
    if (w == 3)
    {
        return vec3(float(i == 0), float(i == 1), float(i == 2));
    }
    if (w == 4)
    {
        vec3 _688;
        if (i == 0)
        {
            _688 = vec3(1.0, 0.0, 0.0);
        }
        else
        {
            vec3 _695;
            if (i == 1)
            {
                _695 = vec3(1.0, 1.0, 0.0);
            }
            else
            {
                bvec3 _704 = bvec3(i == 2);
                _695 = vec3(_704.x ? vec3(0.0, 1.0, 1.0).x : vec3(0.0, 0.0, 1.0).x, _704.y ? vec3(0.0, 1.0, 1.0).y : vec3(0.0, 0.0, 1.0).y, _704.z ? vec3(0.0, 1.0, 1.0).z : vec3(0.0, 0.0, 1.0).z);
            }
            _688 = _695;
        }
        return _688;
    }
    return vec3(float(i < 2), float((i >= 2) && (i < 4)), float(i >= 4));
}

vec3 maskPattern(ivec2 px, inout float average)
{
    int w = P.maskSize & 15;
    bool bgr = (P.maskSize & 16) != 0;
    int x = px.x;
    int y = px.y;
    average = ((w == 2) || (w == 4)) ? 0.5 : 0.3333333432674407958984375;
    if (P.maskType == 3)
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
    vec3 m = stripes(param, param_1);
    if (P.maskType == 2)
    {
        int hh = max(4, (w + 1));
        int off = ((x / w) & 1) * (hh / 2);
        if (((y + off) % hh) == (hh - 1))
        {
            m = vec3(0.0);
        }
        average *= (float(hh - 1) / float(hh));
    }
    return m;
}

vec3 blurAt(vec2 cellPos, float scale)
{
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int j = 0; j < 4; j++)
    {
        for (int i = 0; i < 4; i++)
        {
            vec2 off = vec2(float((i * 2) - 3), float((j * 2) - 3));
            float w = exp((-dot(off, off)) / 12.0);
            vec2 t = clamp(cellPos + (off * scale), vec2(0.5), P.srcSize - vec2(0.5));
            sum += (textureLod(uSignal, t / P.texSize, 0.0).xyz * w);
            wsum += w;
        }
    }
    return sum / vec3(wsum);
}

vec3 toEncoded(inout vec3 c)
{
    if (hdrOut())
    {
        c = max(c, vec3(0.0));
        vec3 _177 = (pow(c, vec3(0.4166666567325592041015625)) * 1.05499994754791259765625) - vec3(0.054999999701976776123046875);
        vec3 _180 = c * 12.9200000762939453125;
        bvec3 _185 = lessThanEqual(c, vec3(0.003130800090730190277099609375));
        vec3 e = vec3(_185.x ? _180.x : _177.x, _185.y ? _180.y : _177.y, _185.z ? _180.z : _177.z);
        return pow(e, vec3(2.2000000476837158203125)) * (float(P.encodeSrgb - 2) / 80.0);
    }
    if (P.encodeSrgb == 0)
    {
        return c;
    }
    vec3 lo = c * 12.9200000762939453125;
    vec3 hi = (pow(c, vec3(0.4166666567325592041015625)) * 1.05499994754791259765625) - vec3(0.054999999701976776123046875);
    bvec3 _219 = lessThanEqual(c, vec3(0.003130800090730190277099609375));
    return vec3(_219.x ? lo.x : hi.x, _219.y ? lo.y : hi.y, _219.z ? lo.z : hi.z);
}

float pixelHash(vec2 p)
{
    vec3 q = fract(p.xyx * 0.103100001811981201171875);
    q += vec3(dot(q, q.yzx + vec3(33.3300018310546875)));
    return fract((q.x + q.y) * q.z);
}

vec3 reflBlurAt(vec2 cellPos, float scale, vec2 px)
{
    float sigma = 2.4500000476837158203125 * scale;
    float R = 2.0 * sigma;
    vec2 param = px;
    float a0 = 6.283185482025146484375 * pixelHash(param);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 32; i++)
    {
        float r = R * sqrt((float(i) + 0.5) / 32.0);
        float a = a0 + (float(i) * 2.3999631404876708984375);
        vec2 off = vec2(cos(a), sin(a)) * r;
        float w = exp(((-0.5) * dot(off, off)) / (sigma * sigma));
        vec2 t = clamp(cellPos + off, vec2(0.5), P.srcSize - vec2(0.5));
        sum += (textureLod(uSignal, t / P.texSize, 0.0).xyz * w);
        wsum += w;
    }
    return sum / vec3(wsum);
}

float bezelGray()
{
    return float((P.bezelStyle >> 4) & 1);
}

vec3 bezelAt(vec2 rel, float dOpen, float dPic, vec4 shape, vec2 px, out float cover)
{
    vec2 half_ = P.outRect.zw * 0.5;
    float T = P.bezelSize;
    float tubeR = max(shape.x * P.outRect.w, (0.0599999986588954925537109375 * P.curve) * P.outRect.w);
    vec2 param = rel;
    vec2 param_1 = half_ + vec2(T);
    float param_2 = tubeR + (shape.w * T);
    float dOuter = roundRect(param, param_1, param_2);
    float _1260;
    if (P.bezelExtended != 0)
    {
        _1260 = 1.0;
    }
    else
    {
        _1260 = clamp(0.5 - dOuter, 0.0, 1.0);
    }
    cover = _1260;
    vec2 toCell = P.srcSize / P.outRect.zw;
    vec2 param_3 = (clamp(rel, -half_, half_) + half_) * toCell;
    float param_4 = 2.0;
    vec3 edgeLight = blurAt(param_3, param_4) * P.brightness;
    vec3 col = (edgeLight * (P.bezelGlow * 0.25)) * exp((-max(dPic, 0.0)) / (0.01200000010430812835693359375 * P.outRect.w));
    float onBezel = clamp(dOpen + 0.5, 0.0, 1.0);
    if (onBezel <= 0.0)
    {
        return col;
    }
    float t = clamp(dOpen / T, 0.0, 1.0);
    vec2 o = max(abs(rel) - half_, vec2(0.0));
    vec2 m = rel;
    if (o.x > 0.0)
    {
        m.x = sign(rel.x) * max(half_.x - (1.60000002384185791015625 * o.x), -half_.x);
    }
    if (o.y > 0.0)
    {
        m.y = sign(rel.y) * max(half_.y - (1.60000002384185791015625 * o.y), -half_.y);
    }
    float spreadCells = 1.5 + ((0.800000011920928955078125 * length(o)) * toCell.y);
    vec2 param_5 = (m + half_) * toCell;
    float param_6 = clamp(spreadCells, 2.0, 3.0);
    vec2 param_7 = px;
    vec3 refl = reflBlurAt(param_5, param_6, param_7) * P.brightness;
    float bevel = 1.0 - smoothstep(shape.y * 0.60000002384185791015625, shape.y, t);
    float k = (P.bezelReflect * mix(0.00999999977648258209228515625, 0.0599999986588954925537109375, bevel)) * exp((-max(0.0, dOpen - (shape.y * T))) / (0.300000011920928955078125 * T));
    float corner = smoothstep(0.0, 0.3499999940395355224609375 * T, min(o.x, o.y));
    k *= (1.0 - (0.550000011920928955078125 * corner));
    float gray = bezelGray();
    float band = (1.0 - smoothstep(0.20000000298023223876953125, 0.449999988079071044921875, t)) * (1.0 - smoothstep(0.0040000001899898052215576171875, 0.00999999977648258209228515625, dOpen / P.outRect.w));
    float lit = mix(band, 1.0, gray);
    vec3 b = vec3(shape.z * gray) + ((((edgeLight * (0.01200000010430812835693359375 * gray)) * exp((-dOpen) / (0.4000000059604644775390625 * T))) + (refl * k)) * lit);
    float seam = ((1.0 - smoothstep(0.0, 1.5, abs(o.x - o.y))) * smoothstep(0.5, 1.5, min(o.x, o.y))) * bevel;
    b += ((refl * ((seam * 0.0599999986588954925537109375) * P.bezelReflect)) * lit);
    bool _1517 = bezelKind() == 2;
    bool _1523;
    if (_1517)
    {
        _1523 = o.x <= 0.0;
    }
    else
    {
        _1523 = _1517;
    }
    if (_1523)
    {
        b += (edgeLight * ((smoothstep(0.5, 1.5, o.y) - smoothstep(2.0, 3.5, o.y)) * 0.07999999821186065673828125));
    }
    if (P.bezelExtended == 0)
    {
        b += ((vec3(shape.z) + (edgeLight * 0.006000000052154064178466796875)) * ((smoothstep(-3.0, -1.0, dOuter) - smoothstep(-1.0, 0.0, dOuter)) * gray));
    }
    return mix(col, b, vec3(onBezel));
}

float ditherNoise(vec2 px)
{
    vec2 param = px;
    vec2 param_1 = px + vec2(57.0, 113.0);
    return (pixelHash(param) + pixelHash(param_1)) - 1.0;
}

vec3 dither(vec3 enc, vec2 px)
{
    vec3 room = clamp(min(enc, vec3(1.0) - enc) / vec3(P.ditherStep), vec3(0.0), vec3(1.0));
    vec2 param = px;
    return enc + (room * (ditherNoise(param) * P.ditherStep));
}

vec3 srgbEncode(vec3 c)
{
    vec3 lo = c * 12.9200000762939453125;
    vec3 hi = (pow(c, vec3(0.4166666567325592041015625)) * 1.05499994754791259765625) - vec3(0.054999999701976776123046875);
    bvec3 _235 = lessThanEqual(c, vec3(0.003130800090730190277099609375));
    return vec3(_235.x ? lo.x : hi.x, _235.y ? lo.y : hi.y, _235.z ? lo.z : hi.z);
}

vec3 srgbDecode(vec3 c)
{
    vec3 lo = c / vec3(12.9200000762939453125);
    vec3 hi = pow((c + vec3(0.054999999701976776123046875)) / vec3(1.05499994754791259765625), vec3(2.400000095367431640625));
    bvec3 _257 = lessThanEqual(c, vec3(0.040449999272823333740234375));
    return vec3(_257.x ? lo.x : hi.x, _257.y ? lo.y : hi.y, _257.z ? lo.z : hi.z);
}

vec3 pqEncode(vec3 nits)
{
    vec3 y = pow(clamp(nits / vec3(10000.0), vec3(0.0), vec3(1.0)), vec3(0.1593017578125));
    return pow((vec3(0.8359375) + (y * 18.8515625)) / (vec3(1.0) + (y * 18.6875)), vec3(78.84375));
}

vec3 pqDecode(vec3 e)
{
    vec3 p = pow(clamp(e, vec3(0.0), vec3(1.0)), vec3(0.0126833133399486541748046875));
    return pow(max(p - vec3(0.8359375), vec3(0.0)) / (vec3(18.8515625) - (p * 18.6875)), vec3(6.277394771575927734375)) * 10000.0;
}

vec3 ditherHdr(vec3 scrgb, vec2 px)
{
    vec3 param = max(scrgb, vec3(0.0)) * 80.0;
    vec3 e = pqEncode(param);
    vec3 room = clamp(min(e, vec3(1.0) - e) / vec3(0.000977517105638980865478515625), vec3(0.0), vec3(1.0));
    vec2 param_1 = px;
    vec3 param_2 = e + (room * (ditherNoise(param_1) * 0.000977517105638980865478515625));
    return pqDecode(param_2) / vec3(80.0);
}

void main()
{
    vec2 _1575;
    if (P._transpose != 0)
    {
        _1575 = vUv.yx;
    }
    else
    {
        _1575 = vUv;
    }
    vec2 uv = _1575;
    vec2 _1589;
    if (P._transpose != 0)
    {
        _1589 = gl_FragCoord.yx;
    }
    else
    {
        _1589 = gl_FragCoord.xy;
    }
    vec2 frag = _1589;
    vec2 s = uv * P.outSize;
    vec2 param = (s - P.outRect.xy) / P.outRect.zw;
    vec2 p = warp(param);
    float ys = p.y * P.srcSize.y;
    float h = 0.5 * max(P.srcSize.y / P.outRect.w, length(vec2(dFdx(ys), dFdy(ys))));
    float radius = (((P.curveType == 1) ? 0.02999999932944774627685546875 : 0.0599999986588954925537109375) * P.curve) * P.outRect.w;
    vec2 q = (abs(p - vec2(0.5)) * P.outRect.zw) - ((P.outRect.zw * 0.5) - vec2(radius));
    float edgeDist = (length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0)) - radius;
    float inside = clamp(0.5 - edgeDist, 0.0, 1.0);
    vec2 rel = (s - P.outRect.xy) - (P.outRect.zw * 0.5);
    int param_1 = bezelKind();
    vec4 shape = bezelShape(param_1);
    float dOpen = 0.0;
    if (bezelKind() != 0)
    {
        vec2 param_2 = rel;
        vec2 param_3 = P.outRect.zw * 0.5;
        float param_4 = max(shape.x * P.outRect.w, radius);
        dOpen = roundRect(param_2, param_3, param_4);
        inside = min(inside, clamp(0.5 - dOpen, 0.0, 1.0));
    }
    vec3 outEnc = vec3(0.0);
    if (inside > 0.0)
    {
        vec2 param_5 = p;
        float param_6 = h;
        vec3 _1734 = scanAt(param_5, param_6);
        vec3 col = _1734;
        if (P.convergence > 0.0)
        {
            vec2 cc = (p * 2.0) - vec2(1.0);
            vec2 off = ((cc * (P.convergence * 0.375)) * dot(cc, cc)) / P.srcSize;
            vec2 param_7 = p + off;
            float param_8 = h;
            vec3 _1766 = scanAt(param_7, param_8);
            col.x = _1766.x;
            vec2 param_9 = p - off;
            float param_10 = h;
            vec3 _1775 = scanAt(param_9, param_10);
            col.z = _1775.z;
        }
        float u = clamp(p.x, 0.0, 1.0);
        float top = P.brightness;
        float H = headroom();
        bool _1789 = P.maskType != 0;
        bool _1796;
        if (_1789)
        {
            _1796 = P.maskStrength > 0.0;
        }
        else
        {
            _1796 = _1789;
        }
        if (_1796)
        {
            ivec2 param_11 = ivec2(floor(frag) - floor(P.outRect.xy)) + ivec2(5040);
            float param_12;
            vec3 _1814 = maskPattern(param_11, param_12);
            float avg = param_12;
            vec3 m = _1814;
            vec3 sFit = min(vec3(P.maskStrength), max(vec3(0.0), (vec3(1.0) - (col / vec3(H))) / vec3(max(9.9999997473787516355514526367188e-05, 1.0 - avg))));
            vec3 s2 = mix(sFit, vec3(P.maskStrength), vec3(P.maskHighlights));
            col *= (mix(vec3(1.0), m, s2) / ((vec3(1.0) - s2) + (s2 * avg)));
            float sHigh = P.maskStrength * P.maskHighlights;
            top *= (1.0 / ((1.0 - sHigh) + (sHigh * avg)));
        }
        if (P.glow > 0.0)
        {
            vec2 param_13 = vec2(u, clamp(p.y, 0.0, 1.0)) * P.srcSize;
            float param_14 = 1.0;
            col = mix(col, blurAt(param_13, param_14), vec3(P.glow));
        }
        col *= P.brightness;
        float peak = max(max(col.x, col.y), col.z);
        float knee = 0.699999988079071044921875 * H;
        if ((top > (H * 1.00010001659393310546875)) && (peak > knee))
        {
            float n = (top - knee) / (H - knee);
            float t = clamp((peak - knee) / (top - knee), 0.0, 1.0);
            col *= ((knee + ((H - knee) * (1.0 - pow(1.0 - t, n)))) / peak);
        }
        vec3 param_15 = clamp(col, vec3(0.0), vec3(H));
        vec3 _1961 = toEncoded(param_15);
        outEnc = _1961 * inside;
    }
    if ((bezelKind() != 0) && (inside < 1.0))
    {
        vec2 param_16 = rel;
        float param_17 = dOpen;
        float param_18 = edgeDist;
        vec4 param_19 = shape;
        vec2 param_20 = frag;
        float param_21;
        vec3 _1984 = bezelAt(param_16, param_17, param_18, param_19, param_20, param_21);
        float cover = param_21;
        vec3 b = _1984;
        vec3 param_22 = clamp(b, vec3(0.0), vec3(1.0));
        vec3 _1991 = toEncoded(param_22);
        outEnc += ((_1991 * (1.0 - inside)) * cover);
    }
    bool _2001 = P.ditherStep > 0.0;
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
        if (P.encodeSrgb != 0)
        {
            vec3 param_23 = outEnc;
            vec2 param_24 = frag;
            outEnc = dither(param_23, param_24);
        }
        else
        {
            vec3 param_25 = clamp(outEnc, vec3(0.0), vec3(1.0));
            vec3 param_26 = srgbEncode(param_25);
            vec2 param_27 = frag;
            vec3 param_28 = dither(param_26, param_27);
            outEnc = srgbDecode(param_28);
        }
    }
    if (hdrOut())
    {
        vec3 param_29 = outEnc;
        vec2 param_30 = frag;
        outEnc = ditherHdr(param_29, param_30);
    }
    outColor = vec4(outEnc, 1.0);
}

