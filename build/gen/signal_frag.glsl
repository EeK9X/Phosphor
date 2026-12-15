#version 330

layout(std140) uniform Params
{
    vec4 row0;
    vec4 row1;
    vec4 row2;
    vec4 inRect;
    vec2 inSize;
    vec2 srcSize;
    vec4 cable;
    int decodeSrgb;
    int lineAverage;
    int frame;
    float black;
    int limited;
    int _transpose;
    int composite;
    int pad2;
} P;

uniform sampler2D uImage;

in vec2 vUv;
layout(location = 0) out vec4 outColor;

vec3 toLinear(vec3 c)
{
    if (P.decodeSrgb == 0)
    {
        return c;
    }
    vec3 lo = c / vec3(12.9200000762939453125);
    vec3 hi = pow((c + vec3(0.054999999701976776123046875)) / vec3(1.05499994754791259765625), vec3(2.400000095367431640625));
    bvec3 _76 = lessThanEqual(c, vec3(0.040449999272823333740234375));
    return vec3(_76.x ? lo.x : hi.x, _76.y ? lo.y : hi.y, _76.z ? lo.z : hi.z);
}

vec3 cellLight(float cx, float cy)
{
    vec2 d = P.inRect.zw / P.srcSize;
    vec2 corner = P.inRect.xy + (vec2(cx, cy) * d);
    vec2 pixels = d * P.inSize;
    int nx = clamp(int(ceil(pixels.x * 0.5)), 1, 4);
    int _124;
    if (P.lineAverage != 0)
    {
        _124 = clamp(int(ceil(pixels.y * 0.5)), 1, 4);
    }
    else
    {
        _124 = 1;
    }
    int ny = _124;
    vec3 sum = vec3(0.0);
    vec2 _184;
    for (int j = 0; j < ny; j++)
    {
        for (int i = 0; i < nx; i++)
        {
            vec2 uv = corner + (d * vec2((float(i) + 0.5) / float(nx), (float(j) + 0.5) / float(ny)));
            if (P._transpose != 0)
            {
                _184 = uv.yx;
            }
            else
            {
                _184 = uv;
            }
            vec3 param = textureLod(uImage, _184, 0.0).xyz;
            sum += toLinear(param);
        }
    }
    return sum / vec3(float(nx * ny));
}

vec3 signalYiq(float cx, float cy)
{
    float param = clamp(cx, 0.0, P.srcSize.x - 1.0);
    float param_1 = cy;
    vec3 e = pow(max(cellLight(param, param_1), vec3(0.0)), vec3(0.4545454680919647216796875));
    if (P.limited != 0)
    {
        e = clamp((e - vec3(0.062745101749897003173828125)) * 1.16438353061676025390625, vec3(0.0), vec3(1.0));
    }
    return vec3(dot(e, vec3(0.2989999949932098388671875, 0.58700001239776611328125, 0.114000000059604644775390625)), dot(e, vec3(0.595899999141693115234375, -0.2745999991893768310546875, -0.3212999999523162841796875)), dot(e, vec3(0.21150000393390655517578125, -0.522700011730194091796875, 0.3111999928951263427734375)));
}

float weight(float k, float sigma)
{
    if (sigma < 0.00999999977648258209228515625)
    {
        return float(k == 0.0);
    }
    return exp(((-k) * k) / ((2.0 * sigma) * sigma));
}

vec3 compositeYiq(vec2 cell)
{
    float pc = P.srcSize.x / 170.6670074462890625;
    float _274;
    if (P.composite == 2)
    {
        _274 = 0.3333333432674407958984375;
    }
    else
    {
        _274 = (P.composite == 3) ? 0.0 : 0.5;
    }
    float _step = _274;
    float phase0 = fract(_step * (cell.y + float(P.frame % 6)));
    int reach = min((int(ceil(2.5 * pc)) + 1), 12);
    int _307 = -reach;
    vec3 px[25];
    for (int k = _307; k <= reach; k++)
    {
        float param = cell.x + float(k);
        float param_1 = cell.y;
        px[k + 12] = signalYiq(param, param_1);
    }
    float x0 = cell.x + 0.5;
    float lo = x0 - (0.5 * pc);
    float hi = x0 + (0.5 * pc);
    float k2 = pc / 6.283185482025146484375;
    float ySum = 0.0;
    float _356 = floor(lo);
    for (float q = _356; q <= floor(hi); q += 1.0)
    {
        float a = max(lo, q);
        float b = min(hi, q + 1.0);
        if (b <= a)
        {
            continue;
        }
        vec3 c = px[clamp(int(q - cell.x), -reach, reach) + 12];
        float ta = 6.283185482025146484375 * ((a / pc) + phase0);
        float tb = 6.283185482025146484375 * ((b / pc) + phase0);
        ySum += (((c.x * (b - a)) + ((c.y * k2) * (sin(tb) - sin(ta)))) - ((c.z * k2) * (cos(tb) - cos(ta))));
    }
    float yW = pc;
    float h = pc / 8.0;
    float cW = 0.0;
    vec2 cSum = vec2(0.0);
    for (int k_1 = -20; k_1 <= 20; k_1++)
    {
        float d = float(k_1) * h;
        int p = clamp(int(floor(x0 + d)) - int(cell.x), -reach, reach);
        vec3 c_1 = px[p + 12];
        float theta = 6.283185482025146484375 * (((x0 + d) / pc) + phase0);
        float ct = cos(theta);
        float st = sin(theta);
        float s = (c_1.x + (c_1.y * ct)) + (c_1.z * st);
        float wc = exp(((-0.5) * (d / pc)) * (d / pc));
        cSum += ((vec2(ct, st) * (s * 2.0)) * wc);
        cW += wc;
    }
    return vec3(ySum / yW, cSum / vec2(cW));
}

float hash(vec2 p)
{
    vec3 q = fract(p.xyx * 0.103100001811981201171875);
    q += vec3(dot(q, q.yzx + vec3(33.3300018310546875)));
    return fract((q.x + q.y) * q.z);
}

void main()
{
    vec2 cell = floor(vUv * P.srcSize);
    float sy = P.cable.x;
    float sc = P.cable.y;
    float ring = P.row1.w;
    float _620;
    if (ring > 0.0)
    {
        _620 = max(1.0, sy * 1.5);
    }
    else
    {
        _620 = 0.0;
    }
    float sr = _620;
    int r = min(int(ceil(2.5 * max(max(sy, sc), sr))), 6);
    float ySum = 0.0;
    float yW = 0.0;
    float rSum = 0.0;
    float rW = 0.0;
    float cW = 0.0;
    vec2 cSum = vec2(0.0);
    int _647 = -r;
    for (int k = _647; k <= r; k++)
    {
        float fk = float(k);
        float param = cell.x + fk;
        float param_1 = cell.y;
        vec3 s = signalYiq(param, param_1);
        float param_2 = fk;
        float param_3 = sy;
        float wy = weight(param_2, param_3);
        float param_4 = fk;
        float param_5 = sc;
        float wc = weight(param_4, param_5);
        float param_6 = fk;
        float param_7 = sr;
        float wr = weight(param_6, param_7);
        ySum += (s.x * wy);
        yW += wy;
        cSum += (s.yz * wc);
        cW += wc;
        rSum += (s.x * wr);
        rW += wr;
    }
    float y = ySum / yW;
    vec2 iq = cSum / vec2(cW);
    if (P.composite != 0)
    {
        vec2 param_8 = cell;
        vec3 c = compositeYiq(param_8);
        y = c.x;
        iq = c.yz;
    }
    if (ring > 0.0)
    {
        y += (ring * (y - (rSum / rW)));
    }
    if (P.cable.w > 0.0)
    {
        float param_9 = cell.x - P.cable.z;
        float param_10 = cell.y;
        y = mix(y, signalYiq(param_9, param_10).x, P.cable.w);
    }
    if (P.row2.w > 0.0)
    {
        vec2 param_11 = cell + vec2(float(P.frame % 1024) * 7.13000011444091796875, 0.0);
        y += (P.row2.w * (hash(param_11) - 0.5));
    }
    vec3 e = vec3((y + (0.95599997043609619140625 * iq.x)) + (0.619000017642974853515625 * iq.y), (y - (0.272000014781951904296875 * iq.x)) - (0.647000014781951904296875 * iq.y), (y - (1.10599994659423828125 * iq.x)) + (1.70299994945526123046875 * iq.y));
    e = vec3(P.black) + (max(e, vec3(0.0)) * (1.0 - P.black));
    vec3 light = pow(e, vec3(P.row0.w));
    vec3 col = vec3(dot(P.row0.xyz, light), dot(P.row1.xyz, light), dot(P.row2.xyz, light));
    outColor = vec4(max(col, vec3(0.0)), 1.0);
}

