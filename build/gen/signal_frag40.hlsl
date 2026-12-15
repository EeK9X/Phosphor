cbuffer Params
{
    float4 P_row0 : packoffset(c0);
    float4 P_row1 : packoffset(c1);
    float4 P_row2 : packoffset(c2);
    float4 P_inRect : packoffset(c3);
    float2 P_inSize : packoffset(c4);
    float2 P_srcSize : packoffset(c4.z);
    float4 P_cable : packoffset(c5);
    int P_decodeSrgb : packoffset(c6);
    int P_lineAverage : packoffset(c6.y);
    int P_frame : packoffset(c6.z);
    float P_black : packoffset(c6.w);
    int P_limited : packoffset(c7);
    int P_transpose : packoffset(c7.y);
    int P_composite : packoffset(c7.z);
    int P_pad2 : packoffset(c7.w);
};

Texture2D<float4> uImage : register(t0);
SamplerState _uImage_sampler : register(s0);

static float2 vUv;
static float4 outColor;

struct SPIRV_Cross_Input
{
    float2 vUv : TEXCOORD0;
};

struct SPIRV_Cross_Output
{
    float4 outColor : SV_Target0;
};

float3 toLinear(float3 c)
{
    if (P_decodeSrgb == 0)
    {
        return c;
    }
    float3 lo = c / 12.9200000762939453125f.xxx;
    float3 hi = pow((c + 0.054999999701976776123046875f.xxx) / 1.05499994754791259765625f.xxx, 2.400000095367431640625f.xxx);
    bool3 _76 = bool3(c.x <= 0.040449999272823333740234375f.xxx.x, c.y <= 0.040449999272823333740234375f.xxx.y, c.z <= 0.040449999272823333740234375f.xxx.z);
    return float3(_76.x ? lo.x : hi.x, _76.y ? lo.y : hi.y, _76.z ? lo.z : hi.z);
}

float3 cellLight(float cx, float cy)
{
    float2 d = P_inRect.zw / P_srcSize;
    float2 corner = P_inRect.xy + (float2(cx, cy) * d);
    float2 pixels = d * P_inSize;
    int nx = clamp(int(ceil(pixels.x * 0.5f)), 1, 4);
    int _124;
    if (P_lineAverage != 0)
    {
        _124 = clamp(int(ceil(pixels.y * 0.5f)), 1, 4);
    }
    else
    {
        _124 = 1;
    }
    int ny = _124;
    float3 sum = 0.0f.xxx;
    float2 _184;
    for (int j = 0; j < ny; j++)
    {
        for (int i = 0; i < nx; i++)
        {
            float2 uv = corner + (d * float2((float(i) + 0.5f) / float(nx), (float(j) + 0.5f) / float(ny)));
            if (P_transpose != 0)
            {
                _184 = uv.yx;
            }
            else
            {
                _184 = uv;
            }
            float3 param = uImage.SampleLevel(_uImage_sampler, _184, 0.0f).xyz;
            sum += toLinear(param);
        }
    }
    return sum / float(nx * ny).xxx;
}

float3 signalYiq(float cx, float cy)
{
    float param = clamp(cx, 0.0f, P_srcSize.x - 1.0f);
    float param_1 = cy;
    float3 e = pow(max(cellLight(param, param_1), 0.0f.xxx), 0.4545454680919647216796875f.xxx);
    if (P_limited != 0)
    {
        e = clamp((e - 0.062745101749897003173828125f.xxx) * 1.16438353061676025390625f, 0.0f.xxx, 1.0f.xxx);
    }
    return float3(dot(e, float3(0.2989999949932098388671875f, 0.58700001239776611328125f, 0.114000000059604644775390625f)), dot(e, float3(0.595899999141693115234375f, -0.2745999991893768310546875f, -0.3212999999523162841796875f)), dot(e, float3(0.21150000393390655517578125f, -0.522700011730194091796875f, 0.3111999928951263427734375f)));
}

float weight(float k, float sigma)
{
    if (sigma < 0.00999999977648258209228515625f)
    {
        return float(k == 0.0f);
    }
    return exp(((-k) * k) / ((2.0f * sigma) * sigma));
}

float3 compositeYiq(float2 cell)
{
    float pc = P_srcSize.x / 170.6670074462890625f;
    float _274;
    if (P_composite == 2)
    {
        _274 = 0.3333333432674407958984375f;
    }
    else
    {
        _274 = (P_composite == 3) ? 0.0f : 0.5f;
    }
    float _step = _274;
    float phase0 = frac(_step * (cell.y + float(P_frame % 6)));
    int reach = min((int(ceil(2.5f * pc)) + 1), 12);
    int _307 = -reach;
    float3 px[25];
    for (int k = _307; k <= reach; k++)
    {
        float param = cell.x + float(k);
        float param_1 = cell.y;
        px[k + 12] = signalYiq(param, param_1);
    }
    float x0 = cell.x + 0.5f;
    float lo = x0 - (0.5f * pc);
    float hi = x0 + (0.5f * pc);
    float k2 = pc / 6.283185482025146484375f;
    float ySum = 0.0f;
    float _356 = floor(lo);
    for (float q = _356; q <= floor(hi); q += 1.0f)
    {
        float a = max(lo, q);
        float b = min(hi, q + 1.0f);
        if (b <= a)
        {
            continue;
        }
        float3 c = px[clamp(int(q - cell.x), -reach, reach) + 12];
        float ta = 6.283185482025146484375f * ((a / pc) + phase0);
        float tb = 6.283185482025146484375f * ((b / pc) + phase0);
        ySum += (((c.x * (b - a)) + ((c.y * k2) * (sin(tb) - sin(ta)))) - ((c.z * k2) * (cos(tb) - cos(ta))));
    }
    float yW = pc;
    float h = pc / 8.0f;
    float cW = 0.0f;
    float2 cSum = 0.0f.xx;
    for (int k_1 = -20; k_1 <= 20; k_1++)
    {
        float d = float(k_1) * h;
        int p = clamp(int(floor(x0 + d)) - int(cell.x), -reach, reach);
        float3 c_1 = px[p + 12];
        float theta = 6.283185482025146484375f * (((x0 + d) / pc) + phase0);
        float ct = cos(theta);
        float st = sin(theta);
        float s = (c_1.x + (c_1.y * ct)) + (c_1.z * st);
        float wc = exp(((-0.5f) * (d / pc)) * (d / pc));
        cSum += ((float2(ct, st) * (s * 2.0f)) * wc);
        cW += wc;
    }
    return float3(ySum / yW, cSum / cW.xx);
}

float hash(float2 p)
{
    float3 q = frac(p.xyx * 0.103100001811981201171875f);
    q += dot(q, q.yzx + 33.3300018310546875f.xxx).xxx;
    return frac((q.x + q.y) * q.z);
}

void frag_main()
{
    float2 cell = floor(vUv * P_srcSize);
    float sy = P_cable.x;
    float sc = P_cable.y;
    float ring = P_row1.w;
    float _620;
    if (ring > 0.0f)
    {
        _620 = max(1.0f, sy * 1.5f);
    }
    else
    {
        _620 = 0.0f;
    }
    float sr = _620;
    int r = min(int(ceil(2.5f * max(max(sy, sc), sr))), 6);
    float ySum = 0.0f;
    float yW = 0.0f;
    float rSum = 0.0f;
    float rW = 0.0f;
    float cW = 0.0f;
    float2 cSum = 0.0f.xx;
    int _647 = -r;
    for (int k = _647; k <= r; k++)
    {
        float fk = float(k);
        float param = cell.x + fk;
        float param_1 = cell.y;
        float3 s = signalYiq(param, param_1);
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
    float2 iq = cSum / cW.xx;
    if (P_composite != 0)
    {
        float2 param_8 = cell;
        float3 c = compositeYiq(param_8);
        y = c.x;
        iq = c.yz;
    }
    if (ring > 0.0f)
    {
        y += (ring * (y - (rSum / rW)));
    }
    if (P_cable.w > 0.0f)
    {
        float param_9 = cell.x - P_cable.z;
        float param_10 = cell.y;
        y = lerp(y, signalYiq(param_9, param_10).x, P_cable.w);
    }
    if (P_row2.w > 0.0f)
    {
        float2 param_11 = cell + float2(float(P_frame % 1024) * 7.13000011444091796875f, 0.0f);
        y += (P_row2.w * (hash(param_11) - 0.5f));
    }
    float3 e = float3((y + (0.95599997043609619140625f * iq.x)) + (0.619000017642974853515625f * iq.y), (y - (0.272000014781951904296875f * iq.x)) - (0.647000014781951904296875f * iq.y), (y - (1.10599994659423828125f * iq.x)) + (1.70299994945526123046875f * iq.y));
    e = P_black.xxx + (max(e, 0.0f.xxx) * (1.0f - P_black));
    float3 light = pow(e, P_row0.w.xxx);
    float3 col = float3(dot(P_row0.xyz, light), dot(P_row1.xyz, light), dot(P_row2.xyz, light));
    outColor = float4(max(col, 0.0f.xxx), 1.0f);
}

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
    vUv = stage_input.vUv;
    frag_main();
    SPIRV_Cross_Output stage_output;
    stage_output.outColor = outColor;
    return stage_output;
}
