#pragma once
namespace skkbot2 {
namespace render {
namespace reshade {
namespace shaders {
static const char* kVertex = R"SKKGLSL(
attribute vec2 a_position;
attribute vec2 a_texCoord;
varying vec2 v_texCoord;

void main() {
    v_texCoord = a_texCoord;
    gl_Position = vec4(a_position, 0.0, 1.0);
}
)SKKGLSL";
static const char* kCas = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_sharpness;
varying vec2 v_texCoord;

vec3 sampleLinear(vec2 uv) {
    vec3 color = texture2D(u_texture, uv).rgb;
    return color * color;
}

void main() {
    vec4 centerSample = texture2D(u_texture, v_texCoord);
    vec3 center = centerSample.rgb * centerSample.rgb;
    vec3 north = sampleLinear(v_texCoord + vec2(0.0, u_invResolution.y));
    vec3 south = sampleLinear(v_texCoord - vec2(0.0, u_invResolution.y));
    vec3 east = sampleLinear(v_texCoord + vec2(u_invResolution.x, 0.0));
    vec3 west = sampleLinear(v_texCoord - vec2(u_invResolution.x, 0.0));

    vec3 minimum = min(min(north, south), min(min(east, west), center));
    vec3 maximum = max(max(north, south), max(max(east, west), center));
    vec3 amplify = sqrt(clamp(
        min(minimum, vec3(1.0) - maximum) / max(maximum, vec3(1e-5)),
        vec3(0.0),
        vec3(1.0)
    ));

    float peak = -1.0 / mix(8.0, 5.0, clamp(u_sharpness, 0.0, 1.0));
    float weight = amplify.g * peak;
    vec3 filtered = (
        (north + south + east + west) * weight + center
    ) / (1.0 + 4.0 * weight);

    gl_FragColor = vec4(sqrt(clamp(filtered, 0.0, 1.0)), centerSample.a);
}
)SKKGLSL";
static const char* kFxaa = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

const float FXAA_EDGE_THRESHOLD = 1.0 / 8.0;
const float FXAA_EDGE_THRESHOLD_MIN = 1.0 / 16.0;
const float FXAA_SEARCH_THRESHOLD = 1.0 / 4.0;
const float FXAA_SUBPIXEL_CAP = 0.5;
const vec3 LUMA = vec3(0.299, 0.587, 0.114);

float sampleLuma(vec2 uv) {
    return dot(texture2D(u_texture, uv).rgb, LUMA);
}

void advanceSearch(
    inout vec2 uv,
    vec2 direction,
    float distance,
    float edgeLuma,
    float threshold,
    inout float lumaDelta,
    inout bool reachedEnd
) {
    if (!reachedEnd) {
        uv += direction * distance;
        lumaDelta = sampleLuma(uv) - edgeLuma;
        reachedEnd = abs(lumaDelta) >= threshold;
    }
}

void main() {
    vec4 rgbaM = texture2D(u_texture, v_texCoord);
    float lumaM = dot(rgbaM.rgb, LUMA);
    float lumaN = sampleLuma(v_texCoord + vec2(0.0, u_invResolution.y));
    float lumaS = sampleLuma(v_texCoord - vec2(0.0, u_invResolution.y));
    float lumaE = sampleLuma(v_texCoord + vec2(u_invResolution.x, 0.0));
    float lumaW = sampleLuma(v_texCoord - vec2(u_invResolution.x, 0.0));

    float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaE, lumaW)));
    float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaE, lumaW)));
    float lumaRange = lumaMax - lumaMin;

    if (lumaRange < max(FXAA_EDGE_THRESHOLD_MIN, lumaMax * FXAA_EDGE_THRESHOLD)) {
        gl_FragColor = rgbaM;
        return;
    }

    float lumaNE = sampleLuma(v_texCoord + u_invResolution);
    float lumaNW = sampleLuma(v_texCoord + vec2(-u_invResolution.x, u_invResolution.y));
    float lumaSE = sampleLuma(v_texCoord + vec2(u_invResolution.x, -u_invResolution.y));
    float lumaSW = sampleLuma(v_texCoord - u_invResolution);

    float horizontalEdge =
        2.0 * abs(lumaN + lumaS - 2.0 * lumaM) +
        abs(lumaNE + lumaSE - 2.0 * lumaE) +
        abs(lumaNW + lumaSW - 2.0 * lumaW);
    float verticalEdge =
        2.0 * abs(lumaE + lumaW - 2.0 * lumaM) +
        abs(lumaNE + lumaNW - 2.0 * lumaN) +
        abs(lumaSE + lumaSW - 2.0 * lumaS);
    bool isHorizontal = horizontalEdge >= verticalEdge;

    float positiveLuma = isHorizontal ? lumaN : lumaE;
    float negativeLuma = isHorizontal ? lumaS : lumaW;
    float positiveGradient = abs(positiveLuma - lumaM);
    float negativeGradient = abs(negativeLuma - lumaM);
    float pixelStep = isHorizontal ? u_invResolution.y : u_invResolution.x;

    float oppositeLuma = positiveLuma;
    float gradient = positiveGradient;
    if (negativeGradient > positiveGradient) {
        pixelStep = -pixelStep;
        oppositeLuma = negativeLuma;
        gradient = negativeGradient;
    }

    float edgeLuma = 0.5 * (lumaM + oppositeLuma);
    float searchThreshold = gradient * FXAA_SEARCH_THRESHOLD;
    vec2 edgeStep = isHorizontal
        ? vec2(u_invResolution.x, 0.0)
        : vec2(0.0, u_invResolution.y);
    vec2 edgeUv = v_texCoord;
    if (isHorizontal) {
        edgeUv.y += 0.5 * pixelStep;
    }
    else {
        edgeUv.x += 0.5 * pixelStep;
    }

    vec2 positiveUv = edgeUv;
    vec2 negativeUv = edgeUv;
    float positiveDelta = 0.0;
    float negativeDelta = 0.0;
    bool positiveReached = false;
    bool negativeReached = false;

    advanceSearch(
        positiveUv, edgeStep, 1.0, edgeLuma, searchThreshold, positiveDelta, positiveReached
    );
    advanceSearch(
        negativeUv, -edgeStep, 1.0, edgeLuma, searchThreshold, negativeDelta, negativeReached
    );
    advanceSearch(
        positiveUv, edgeStep, 1.5, edgeLuma, searchThreshold, positiveDelta, positiveReached
    );
    advanceSearch(
        negativeUv, -edgeStep, 1.5, edgeLuma, searchThreshold, negativeDelta, negativeReached
    );
    advanceSearch(
        positiveUv, edgeStep, 2.0, edgeLuma, searchThreshold, positiveDelta, positiveReached
    );
    advanceSearch(
        negativeUv, -edgeStep, 2.0, edgeLuma, searchThreshold, negativeDelta, negativeReached
    );
    advanceSearch(
        positiveUv, edgeStep, 2.0, edgeLuma, searchThreshold, positiveDelta, positiveReached
    );
    advanceSearch(
        negativeUv, -edgeStep, 2.0, edgeLuma, searchThreshold, negativeDelta, negativeReached
    );
    advanceSearch(
        positiveUv, edgeStep, 2.0, edgeLuma, searchThreshold, positiveDelta, positiveReached
    );
    advanceSearch(
        negativeUv, -edgeStep, 2.0, edgeLuma, searchThreshold, negativeDelta, negativeReached
    );
    advanceSearch(
        positiveUv, edgeStep, 4.0, edgeLuma, searchThreshold, positiveDelta, positiveReached
    );
    advanceSearch(
        negativeUv, -edgeStep, 4.0, edgeLuma, searchThreshold, negativeDelta, negativeReached
    );

    if (!positiveReached) {
        positiveUv += edgeStep * 8.0;
    }
    if (!negativeReached) {
        negativeUv -= edgeStep * 8.0;
    }

    float positiveDistance = isHorizontal
        ? positiveUv.x - v_texCoord.x
        : positiveUv.y - v_texCoord.y;
    float negativeDistance = isHorizontal
        ? v_texCoord.x - negativeUv.x
        : v_texCoord.y - negativeUv.y;
    bool usePositive = positiveDistance <= negativeDistance;
    float nearestDistance = min(positiveDistance, negativeDistance);
    float edgeBlend = 0.5 - nearestDistance / (positiveDistance + negativeDistance);
    float endpointDelta = usePositive ? positiveDelta : negativeDelta;
    bool endpointReached = usePositive ? positiveReached : negativeReached;
    bool correctVariation = (endpointDelta < 0.0) != (lumaM < edgeLuma);
    if (!endpointReached || !correctVariation) {
        edgeBlend = 0.0;
    }

    float neighborhoodLuma = (
        2.0 * (lumaN + lumaS + lumaE + lumaW) +
        lumaNE + lumaNW + lumaSE + lumaSW
    ) / 12.0;
    float subpixelBlend = clamp(
        abs(neighborhoodLuma - lumaM) / lumaRange,
        0.0,
        1.0
    );
    subpixelBlend = smoothstep(0.0, 1.0, subpixelBlend);
    subpixelBlend *= subpixelBlend * FXAA_SUBPIXEL_CAP;

    float finalBlend = max(edgeBlend, subpixelBlend);
    vec2 finalUv = v_texCoord;
    if (isHorizontal) {
        finalUv.y += pixelStep * finalBlend;
    }
    else {
        finalUv.x += pixelStep * finalBlend;
    }

    gl_FragColor = vec4(texture2D(u_texture, finalUv).rgb, rgbaM.a);
}
)SKKGLSL";
static const char* kRenderScale = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

void main() {
    vec2 uv = clamp(v_texCoord, 0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    gl_FragColor = texture2D(u_texture, uv);
}
)SKKGLSL";
static const char* kGrayscale = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

void main() {
    vec2 uv = clamp(v_texCoord, 0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    vec4 source = texture2D(u_texture, uv);
    float luminance = dot(source.rgb, vec3(0.2126, 0.7152, 0.0722));
    gl_FragColor = vec4(vec3(luminance), source.a);
}
)SKKGLSL";
static const char* kPixelate = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

void main() {
    vec2 sourceUv = clamp(
        v_texCoord,
        0.5 * u_invResolution,
        vec2(1.0) - 0.5 * u_invResolution
    );
    vec4 source = texture2D(u_texture, sourceUv);
    float displayScale = (1.0 / u_invResolution.y) / 1080.0;
    float blockSize = max(floor(4.0 * displayScale + 0.5), 1.0);
    vec2 pixel = v_texCoord / u_invResolution;
    vec2 uv = (floor(pixel / blockSize) + 0.5) * blockSize * u_invResolution;
    uv = clamp(uv, 0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    gl_FragColor = vec4(texture2D(u_texture, uv).rgb, source.a);
}
)SKKGLSL";
static const char* kInvert = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

void main() {
    vec2 uv = clamp(v_texCoord, 0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    vec4 source = texture2D(u_texture, uv);
    gl_FragColor = vec4(1.0 - source.rgb, source.a);
}
)SKKGLSL";
static const char* kFlip = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

void main() {
    vec2 uv = clamp(
        vec2(v_texCoord.x, 1.0 - v_texCoord.y),
        0.5 * u_invResolution,
        vec2(1.0) - 0.5 * u_invResolution
    );
    gl_FragColor = texture2D(u_texture, uv);
}
)SKKGLSL";
static const char* kDithering = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

float bayer2(vec2 cell) {
    if (cell.y < 1.0) {
        return cell.x < 1.0 ? 0.0 : 2.0;
    }
    return cell.x < 1.0 ? 3.0 : 1.0;
}

float bayer4Value(vec2 cell) {
    cell = mod(floor(cell), 4.0);
    return 4.0 * bayer2(mod(cell, 2.0)) + bayer2(floor(cell / 2.0));
}

void main() {
    float displayScale = (1.0 / u_invResolution.y) / 1080.0;
    float cellSize = max(floor(4.0 * displayScale + 0.5), 1.0);
    vec2 cell = floor((v_texCoord / u_invResolution) / cellSize);
    vec2 uv = (cell + 0.5) * cellSize * u_invResolution;
    uv = clamp(uv, 0.5 * u_invResolution, vec2(1.0) - 0.5 * u_invResolution);
    vec4 source = texture2D(u_texture, uv);
    float threshold = (bayer4Value(cell) + 0.5) / 16.0;
    vec3 channelMax = vec3(7.0, 7.0, 3.0);
    vec3 scaled = source.rgb * channelMax;
    vec3 color = (floor(scaled) + step(vec3(threshold), fract(scaled))) / channelMax;
    gl_FragColor = vec4(clamp(color, 0.0, 1.0), source.a);
}
)SKKGLSL";
static const char* kVhs = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
varying vec2 v_texCoord;

const float PI = 3.14159265;
const float DISTORTION_STRENGTH = 0.5;

vec3 sampleVhs(vec2 uv) {
    if (0.5 < abs(uv.x - 0.5)) {
        return vec3(0.1);
    }
    return texture2D(u_texture, uv).rgb;
}

float hash(vec2 value) {
    vec3 value3 = fract(value.xyx * 0.1031);
    value3 += dot(value3, value3.yzx + 33.33);
    return fract((value3.x + value3.y) * value3.z);
}

float interpolatedHash(vec2 value, float resolution) {
    vec2 scaledValue = value * resolution;
    float invResolution = 1.0 / resolution;
    vec2 base = floor(scaledValue) * invResolution;
    float h00 = hash(base);
    float h10 = hash(base + vec2(invResolution, 0.0));
    float h01 = hash(base + vec2(0.0, invResolution));
    float h11 = hash(base + vec2(invResolution));
    vec2 phase = smoothstep(vec2(0.0), vec2(1.0), fract(scaledValue));
    return mix(mix(h00, h10, phase.x), mix(h01, h11, phase.x), phase.y);
}

float noise(vec2 value) {
    float sum = 0.0;
    float resolution = 4.0;
    float weight = 0.5;
    for (int octave = 1; octave < 3; ++octave) {
        sum += interpolatedHash(value + vec2(float(octave)), resolution) * weight;
        resolution *= 2.0;
        weight *= 0.5;
    }
    return sum * (85.0 / 64.0);
}

void main() {
    vec2 uv = clamp(
        v_texCoord,
        0.5 * u_invResolution,
        vec2(1.0) - 0.5 * u_invResolution
    );
    vec2 distortedUv = uv;

    distortedUv.x +=
        (noise(vec2(distortedUv.y, u_time)) - 0.5) * 0.005 * DISTORTION_STRENGTH;
    float highFrequencyOffset = noise(vec2(distortedUv.y * 100.0, u_time * 10.0)) - 0.5;
    distortedUv.x += highFrequencyOffset * 0.01 * DISTORTION_STRENGTH;

    float creasePhase = clamp(
        (sin(distortedUv.y * 8.0 - u_time * PI * 1.2) - 0.92) * noise(vec2(u_time)),
        0.0,
        0.01
    ) * 10.0;
    float creaseNoise = max(highFrequencyOffset, 0.0);
    distortedUv.x -= creaseNoise * creasePhase * DISTORTION_STRENGTH;

    float switchingPhase = 1.0 - smoothstep(0.0, 0.03, distortedUv.y);
    distortedUv.y += switchingPhase * 0.3 * DISTORTION_STRENGTH;
    distortedUv.x +=
        switchingPhase * highFrequencyOffset * 0.2 * DISTORTION_STRENGTH;

    vec3 centerColor = vec3(0.0);
    vec3 chromaBlur = vec3(0.0);
    for (int tap = 0; tap < 7; ++tap) {
        float offset = float(tap) - 6.0;
        vec3 tapColor =
            sampleVhs(distortedUv + vec2(offset, 0.0) * 0.007 * DISTORTION_STRENGTH);
        if (tap == 6) {
            centerColor = tapColor;
        }
        if (tap >= 4) {
            chromaBlur.r += tapColor.r;
        }
        if (tap >= 2 && tap <= 4) {
            chromaBlur.g += tapColor.g;
        }
        if (tap <= 2) {
            chromaBlur.b += tapColor.b;
        }
    }

    vec3 color = centerColor;
    // Real NTSC/VHS chroma subsampling: keep sharp luma (Y), horizontally blur
    // only chroma (I, Q) instead of additively washing out RGB (+0.7/3.0).
    vec3 blurRgb = chromaBlur * (1.0 / 3.0);
    float yCenter = dot(centerColor, vec3(0.299, 0.587, 0.114));
    float yBlur   = dot(blurRgb, vec3(0.299, 0.587, 0.114));
    vec3 chromaOnly = blurRgb - vec3(yBlur);
    color = clamp(vec3(yCenter) + mix(centerColor - vec3(yCenter), chromaOnly, 0.72), 0.0, 1.0);
    color *= 1.0 - creasePhase;
    color = mix(color, color.yzx, switchingPhase * 0.55);
    color *= 0.94;

    color *= 1.0 + clamp(
        noise(vec2(0.0, uv.y + u_time * 0.2)) * 0.6 - 0.25,
        0.0,
        0.1
    );

    gl_FragColor = vec4(color, texture2D(u_texture, uv).a);
}
)SKKGLSL";
static const char* kCrt = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

vec2 crtCurve(vec2 uv) {
    vec2 c = uv * 2.0 - 1.0;
    c *= vec2(1.0 + (c.y * c.y) * 0.032, 1.0 + (c.x * c.x) * 0.042);
    return c * 0.5 + 0.5;
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    vec2 uv = crtCurve(v_texCoord);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        gl_FragColor = vec4(0.0, 0.0, 0.0, src.a);
        return;
    }

    // Gentle phosphor convergence + soft horizontal halation (crt-easymode-halation style).
    vec2 px = u_invResolution;
    vec3 col;
    col.r = texture2D(u_texture, uv + vec2( px.x * 0.55, 0.0)).r;
    col.g = texture2D(u_texture, uv).g;
    col.b = texture2D(u_texture, uv - vec2( px.x * 0.55, 0.0)).b;

    vec3 halo = (
        texture2D(u_texture, clamp(uv + vec2( px.x * 2.0, 0.0), 0.0, 1.0)).rgb +
        texture2D(u_texture, clamp(uv - vec2( px.x * 2.0, 0.0), 0.0, 1.0)).rgb +
        texture2D(u_texture, clamp(uv + vec2(0.0,  px.y * 1.5), 0.0, 1.0)).rgb +
        texture2D(u_texture, clamp(uv - vec2(0.0,  px.y * 1.5), 0.0, 1.0)).rgb
    ) * 0.25;
    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(col, max(col, halo * 1.08), 0.22 * smoothstep(0.35, 1.0, luma));

    // Resolution-aware scanlines (brighter beams expand slightly like a real CRT).
    float height = 1.0 / max(px.y, 1e-6);
    float displayScale = max(height / 1080.0, 0.5);
    float beamY = (uv.y * height) / displayScale;
    float scan = 0.5 + 0.5 * sin(beamY * 3.14159265 * 0.92);
    float scanMask = mix(0.76, 1.0, pow(max(scan, 0.0), mix(1.25, 0.55, luma)));
    col *= scanMask;

    // Subtle RGB aperture-grille phosphor triad mask.
    float gx = mod(gl_FragCoord.x / displayScale, 3.0);
    vec3 grille = vec3(0.92, 0.92, 0.92);
    if (gx < 1.0) grille.r = 1.06;
    else if (gx < 2.0) grille.g = 1.06;
    else grille.b = 1.06;
    col *= grille;

    // Soft bezel vignette + slight brightness compensation for scanline/mask loss.
    vec2 edge = uv * (1.0 - uv);
    float vig = smoothstep(0.0, 0.015, min(edge.x, edge.y));
    col *= mix(0.84, 1.12, pow(max(edge.x * edge.y * 16.0, 0.0), 0.14)) * vig;

    gl_FragColor = vec4(clamp(col, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kBloomPrefilter = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_threshold;

// Soft-knee bright pass (eliminates harsh popping on mid-bright GD objects).
vec3 brightPass(vec3 color) {
    float luma = max(max(color.r, color.g), color.b);
    float knee = max(0.08, u_threshold * 0.25);
    float soft = clamp(luma - u_threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / max(4.0 * knee, 0.0001);
    float contrib = max(soft, luma - u_threshold) / max(luma, 0.0001);
    return clamp(color * contrib / max(1.0 - u_threshold, 0.001), vec3(0.0), vec3(1.0));
}

// Karis weight suppresses single-pixel specular fireflies during movement.
float karisWeight(vec3 c) {
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + l);
}

void main() {
    vec2 baseUv = gl_FragCoord.xy * 2.0 * u_invResolution;
    vec2 d = u_invResolution * 0.5;
    vec3 s0 = brightPass(texture2D(u_texture, clamp(baseUv + vec2(-d.x, -d.y), 0.0, 1.0)).rgb);
    vec3 s1 = brightPass(texture2D(u_texture, clamp(baseUv + vec2( d.x, -d.y), 0.0, 1.0)).rgb);
    vec3 s2 = brightPass(texture2D(u_texture, clamp(baseUv + vec2(-d.x,  d.y), 0.0, 1.0)).rgb);
    vec3 s3 = brightPass(texture2D(u_texture, clamp(baseUv + vec2( d.x,  d.y), 0.0, 1.0)).rgb);
    float w0 = karisWeight(s0);
    float w1 = karisWeight(s1);
    float w2 = karisWeight(s2);
    float w3 = karisWeight(s3);
    vec3 outCol = (s0 * w0 + s1 * w1 + s2 * w2 + s3 * w3) / max(w0 + w1 + w2 + w3, 0.0001);
    gl_FragColor = vec4(outCol, 1.0);
}
)SKKGLSL";
static const char* kBloomBlur = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_texelStep;
varying vec2 v_texCoord;

// Dual Kawase downsample pass (5 taps; inspired by Anagrama Hyperblur).
void main() {
    vec3 sum = texture2D(u_texture, v_texCoord).rgb * 4.0;
    sum += texture2D(u_texture, clamp(v_texCoord - u_texelStep, 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + u_texelStep, 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2( u_texelStep.x, -u_texelStep.y), 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2(-u_texelStep.x,  u_texelStep.y), 0.0, 1.0)).rgb;
    gl_FragColor = vec4(sum * 0.125, 1.0);
}
)SKKGLSL";
static const char* kBloomUp = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_texelStep;
varying vec2 v_texCoord;

// Dual Kawase upsample pass (8 taps; smooth multi-scale falloff).
void main() {
    vec3 sum = texture2D(u_texture, clamp(v_texCoord + vec2(-u_texelStep.x * 2.0, 0.0), 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2(-u_texelStep.x,  u_texelStep.y), 0.0, 1.0)).rgb * 2.0;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2( 0.0,  u_texelStep.y * 2.0), 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2( u_texelStep.x,  u_texelStep.y), 0.0, 1.0)).rgb * 2.0;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2( u_texelStep.x * 2.0, 0.0), 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2( u_texelStep.x, -u_texelStep.y), 0.0, 1.0)).rgb * 2.0;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2( 0.0, -u_texelStep.y * 2.0), 0.0, 1.0)).rgb;
    sum += texture2D(u_texture, clamp(v_texCoord + vec2(-u_texelStep.x, -u_texelStep.y), 0.0, 1.0)).rgb * 2.0;
    gl_FragColor = vec4(sum / 12.0, 1.0);
}
)SKKGLSL";
static const char* kBloomComposite = R"SKKGLSL(
uniform sampler2D u_source;
uniform sampler2D u_bloom;
uniform float u_intensity;
varying vec2 v_texCoord;

void main() {
    vec4 source = texture2D(u_source, v_texCoord);
    vec3 bloom = texture2D(u_bloom, v_texCoord).rgb;
    gl_FragColor = vec4(clamp(source.rgb + bloom * u_intensity, 0.0, 1.0), source.a);
}
)SKKGLSL";
static const char* kAberration = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    float aspect = max(u_invResolution.y, 1e-6) / max(u_invResolution.x, 1e-6);
    vec2 dir = v_texCoord - 0.5;
    float r = length(vec2(dir.x * aspect, dir.y));
    // True radial lens dispersion: 0 at center, grows smoothly toward corners.
    vec2 offset = dir * (r * r * u_strength * 2.0);

    float red   = texture2D(u_texture, clamp(v_texCoord - offset, 0.0, 1.0)).r;
    float green = texture2D(u_texture, v_texCoord).g;
    float blue  = texture2D(u_texture, clamp(v_texCoord + offset, 0.0, 1.0)).b;

    gl_FragColor = vec4(red, green, blue, texture2D(u_texture, v_texCoord).a);
}
)SKKGLSL";
static const char* kNeon = R"SKKGLSL(
uniform sampler2D u_texture;
uniform float u_time;
uniform vec2 u_invResolution;
varying vec2 v_texCoord;

vec3 hsv2rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

void main() {
    vec4 base = texture2D(u_texture, v_texCoord);
    float hue = fract(u_time + v_texCoord.x * (0.5 + u_invResolution.x) + v_texCoord.y * 0.3);
    vec3 rainbow = hsv2rgb(vec3(hue, 0.8, 1.0));

    vec3 neonColor = mix(base.rgb, base.rgb * rainbow * 1.5, 0.5);
    gl_FragColor = vec4(neonColor, base.a);
}
)SKKGLSL";
static const char* kRadialBlur = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    vec2 center = vec2(0.5, 0.5);
    vec2 dir = v_texCoord - center;
    float dist = length(dir);

    float factor = smoothstep(0.2, 1.0, dist) * u_strength;
    vec2 step = dir * factor;

    vec4 color = vec4(0.0);
    for (int i = -7; i <= 7; i++) {
        vec2 sampleUv = v_texCoord + step * float(i) + u_invResolution * 0.001;
        color += texture2D(u_texture, sampleUv);
    }
    gl_FragColor = color / 15.0;
}
)SKKGLSL";
static const char* kVignette = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    // Physical (aspect-corrected) radius normalised so corners sit at r = 1.
    // The reference formula smoothstep(0.8, 0.4, len * (1 + strength))
    // reached full black inside the frame and painted a hard dark circle over
    // the whole picture; this keeps the centre untouched and fades only the
    // outer edge smoothly, with a bounded amount controlled by u_strength.
    float aspect = u_invResolution.y / u_invResolution.x;  // W / H
    vec2 uv = v_texCoord - 0.5;
    uv.x *= aspect;
    float corner = length(vec2(0.5 * aspect, 0.5));
    float r = clamp(length(uv) / max(corner, 0.0001), 0.0, 1.0);
    float falloff = smoothstep(0.55, 1.10, r);
    float amount = clamp(u_strength, 0.0, 1.0) * 0.75;
    color.rgb *= 1.0 - falloff * amount;
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kHalftone = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_scale;
varying vec2 v_texCoord;

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    float luma = dot(color.rgb, vec3(0.299, 0.587, 0.114));

    vec2 resolution = 1.0 / u_invResolution;
    vec2 st = v_texCoord * (resolution / u_scale);
    vec2 nearest = floor(st) + 0.5;
    vec2 dist = st - nearest;
    float radius = length(dist) * 2.0;

    float threshold = sqrt(max(1.0 - luma, 0.0));
    float dot = 1.0 - smoothstep(threshold - 0.1, threshold + 0.1, radius);

    vec3 finalColor = mix(vec3(0.0), color.rgb, dot);
    gl_FragColor = vec4(finalColor, color.a);
}
)SKKGLSL";
static const char* kGodRays = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

float godRayNoise(vec2 p) {
    // Jorge Jimenez Interleaved Gradient Noise (eliminates raymarch banding).
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
    vec2 lightPosition = vec2(0.5, 0.56);
    vec2 delta = lightPosition - v_texCoord;
    vec2 stepUv = delta * (u_strength / 32.0);
    
    // Dither starting step on the real pixel grid to destroy concentric banding.
    float jitter = godRayNoise(gl_FragCoord.xy) * 0.99;
    vec2 sampleUv = v_texCoord + stepUv * jitter;
    
    vec3 rays = vec3(0.0);
    float weight = 1.0;
    float totalWeight = 0.0;
    
    for (int i = 0; i < 32; i++) {
        vec3 s = texture2D(u_texture, clamp(sampleUv, 0.0, 1.0)).rgb;
        // Rec.709 luminance gate so only bright highlights cast crepuscular rays.
        float lum = dot(s, vec3(0.2126, 0.7152, 0.0722));
        s *= smoothstep(0.55, 0.92, lum);
        rays += s * weight;
        totalWeight += weight;
        sampleUv += stepUv;
        weight *= 0.945;
    }
    
    rays /= max(totalWeight, 0.001);
    vec4 base = texture2D(u_texture, v_texCoord);
    vec3 radialGlow = vec3(1.0, 0.92, 0.78) * rays * u_strength * 0.68;
    gl_FragColor = vec4(base.rgb + radialGlow, base.a);
}
)SKKGLSL";
static const char* kWobble = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
varying vec2 v_texCoord;

void main() {
    vec2 uv = v_texCoord;
    float t = u_time;
    
    // Natural handheld camera motion: low-frequency breath & drift
    float driftX = sin(t * 1.1) * 0.55 + sin(t * 2.3 + 1.2) * 0.35 + cos(t * 0.6 + 2.1) * 0.25;
    float driftY = cos(t * 0.95 + 0.8) * 0.5 + sin(t * 1.9 + 3.4) * 0.3 + sin(t * 0.5) * 0.2;
    
    // Hand tremors & shake
    float tremorX = (sin(t * 18.3) * cos(t * 23.7 + 0.5)) * 0.25;
    float tremorY = (cos(t * 19.1 + 0.3) * sin(t * 24.4)) * 0.25;
    
    // Subtle rotational shake around center
    vec2 centered = uv - 0.5;
    float rotAngle = (sin(t * 1.3) * 0.008 + sin(t * 15.5) * 0.0025);
    vec2 rotated = vec2(
        centered.x * cos(rotAngle) - centered.y * sin(rotAngle),
        centered.x * sin(rotAngle) + centered.y * cos(rotAngle)
    ) + 0.5;
    
    // Scale the movement in pixels so it stays subtle at every resolution.
    float pixel = max(u_invResolution.x, u_invResolution.y);
    vec2 offset = vec2(driftX + tremorX, driftY + tremorY) * pixel * 3.0;
    vec2 finalUv = rotated + offset;
    
    // Clamp within valid texture bounds
    gl_FragColor = texture2D(u_texture, clamp(finalUv, 0.0, 1.0));
}
)SKKGLSL";
static const char* kParallax = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_depth;
uniform float u_time;
varying vec2 v_texCoord;

void main() {
    vec2 uv = v_texCoord;
    vec2 center = vec2(0.5, 0.5);
    vec2 dir = uv - center;
    float dist = length(dir);
    
    // Parallax depth layering effect (foreground vs midground vs background)
    float wave = sin(u_time * 1.8 + uv.y * 6.0) * 0.02;
    // Keep the simulated depth displacement resolution-aware.
    float pixel = max(u_invResolution.x, u_invResolution.y);
    float depthFactor = u_depth * (dist * 0.25 + wave) * (1.0 + pixel * 240.0);
    
    vec2 parallaxUv = uv + dir * depthFactor;
    
    // Chromatic separation based on simulated depth
    float r = texture2D(u_texture, clamp(parallaxUv + dir * (u_depth * 0.015), 0.0, 1.0)).r;
    float g = texture2D(u_texture, clamp(parallaxUv, 0.0, 1.0)).g;
    float b = texture2D(u_texture, clamp(parallaxUv - dir * (u_depth * 0.015), 0.0, 1.0)).b;
    float a = texture2D(u_texture, clamp(parallaxUv, 0.0, 1.0)).a;
    
    gl_FragColor = vec4(r, g, b, a);
}
)SKKGLSL";
static const char* kSplitScreen = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_mode; // 0: Horizontal split (top/bottom), 1: Vertical split (left/right), 2: Quad (2x2)
uniform float u_borderWidth;
varying vec2 v_texCoord;

void main() {
    vec2 uv = v_texCoord;
    vec2 mappedUv = uv;
    bool isBorder = false;
    // Border width is expressed in screen pixels and therefore needs the
    // inverse resolution to remain stable on different displays.
    float borderThick = max(max(u_invResolution.x, u_invResolution.y),
                            u_borderWidth * max(u_invResolution.x, u_invResolution.y));
    
    if (u_mode < 0.5) {
        // Horizontal split (Top / Bottom duplicate)
        mappedUv.y = fract(uv.y * 2.0);
        if (abs(uv.y - 0.5) < borderThick) {
            isBorder = true;
        }
    } else if (u_mode < 1.5) {
        // Vertical split (Left / Right duplicate)
        mappedUv.x = fract(uv.x * 2.0);
        if (abs(uv.x - 0.5) < borderThick) {
            isBorder = true;
        }
    } else {
        // Quad 2x2 split
        mappedUv = fract(uv * 2.0);
        if (abs(uv.x - 0.5) < borderThick || abs(uv.y - 0.5) < borderThick) {
            isBorder = true;
        }
    }
    
    if (isBorder) {
        gl_FragColor = vec4(0.08, 0.08, 0.12, 1.0);
    } else {
        gl_FragColor = texture2D(u_texture, clamp(mappedUv, 0.0, 1.0));
    }
}
)SKKGLSL";
static const char* kSepia = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    vec3 sepia = vec3(
        dot(color.rgb, vec3(0.393, 0.769, 0.189)),
        dot(color.rgb, vec3(0.349, 0.686, 0.168)),
        dot(color.rgb, vec3(0.272, 0.534, 0.131))
    );
    float grain = fract(sin(dot(v_texCoord + u_invResolution, vec2(12.9898, 78.233))) * 43758.5453);
    color.rgb = mix(color.rgb, clamp(sepia + (grain - 0.5) * 0.025, 0.0, 1.0), u_strength);
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kPosterize = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_levels;
varying vec2 v_texCoord;

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    float levels = max(2.0, u_levels + u_invResolution.x * 0.001);
    color.rgb = floor(color.rgb * (levels - 1.0) + 0.5) / (levels - 1.0);
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kFilmGrain = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

// High quality, stable hash function without large precision overflow
float hash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);

    // Resolution-aware coordinate calculation
    vec2 res = vec2(1.0 / max(u_invResolution.x, 0.0001), 1.0 / max(u_invResolution.y, 0.0001));
    vec2 coord = v_texCoord * res;

    // Time seed in a smooth loop
    float seed = fract(u_time * 23.47);

    // Multi-layer grain noise
    float fine = hash(coord + vec2(seed * 43.1, seed * 19.7)) - 0.5;
    float coarse = hash(floor(coord * 0.5) + vec2(seed * 29.3, seed * 71.9)) - 0.5;
    float grain = fine * 0.75 + coarse * 0.25;

    // Silver-halide luminance weighting: peaks in midtones, clean blacks/whites.
    float luma = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
    float lumaWeight = 0.15 + 0.85 * smoothstep(0.0, 0.18, luma) * (1.0 - smoothstep(0.82, 1.0, luma));

    float amount = u_strength * lumaWeight * 0.28;
    color.rgb = clamp(color.rgb + grain * amount, 0.0, 1.0);
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kDepthFocus = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;
void main() {
    float focus = 0.52;
    float blur = smoothstep(0.08, 0.45, abs(v_texCoord.y - focus)) * u_strength;
    vec2 stepUv = vec2(u_invResolution.x * blur * 12.0, 0.0);
    vec4 color = texture2D(u_texture, v_texCoord) * 0.28;
    color += texture2D(u_texture, v_texCoord - stepUv) * 0.18;
    color += texture2D(u_texture, v_texCoord + stepUv) * 0.18;
    color += texture2D(u_texture, v_texCoord - stepUv * 2.0) * 0.18;
    color += texture2D(u_texture, v_texCoord + stepUv * 2.0) * 0.18;
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kLensFlare = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

vec3 getBright(vec2 uv) {
    vec3 c = texture2D(u_texture, clamp(uv, 0.0, 1.0)).rgb;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float threshold = 0.68;
    return c * max(0.0, lum - threshold) / max(lum, 0.0001);
}

void main() {
    vec4 base = texture2D(u_texture, v_texCoord);
    vec2 center = vec2(0.5, 0.5);
    vec2 uv = v_texCoord;
    vec2 toCenter = center - uv;
    vec2 stepDir = normalize(toCenter + vec2(0.00001));

    // 1. Anamorphic horizontal streak with chromatic dispersion
    vec3 streak = vec3(0.0);
    for (int i = -8; i <= 8; i++) {
        float fi = float(i);
        float weight = exp(-0.06 * fi * fi);
        vec2 streakUv = uv + vec2(fi * u_invResolution.x * 4.5, 0.0);
        float r = getBright(streakUv + vec2(u_invResolution.x * 2.0, 0.0)).r;
        float g = getBright(streakUv).g;
        float b = getBright(streakUv - vec2(u_invResolution.x * 2.0, 0.0)).b;
        streak += vec3(r, g, b) * weight;
    }
    streak *= 0.11;
    vec3 streakColor = vec3(0.35, 0.65, 1.0) * streak;

    // 2. Multi-element optical ghost reflections along center vector
    vec3 ghosts = vec3(0.0);
    for (int n = 1; n <= 4; n++) {
        float fn = float(n);
        // Keep ghost samples inside the image. Wrapping them with fract caused
        // bright pixels at one edge to abruptly reappear on the opposite edge.
        float scale = 1.0 - fn * 0.18;
        vec2 gUv = center + (uv - center) * scale;
        float d = length(uv - center);
        float weight = 1.0 - smoothstep(0.18, 0.72, d);
        vec3 gBright = getBright(gUv);
        vec3 tint = mix(vec3(0.3, 0.8, 1.0), vec3(1.0, 0.4, 0.2), float(n) / 4.0);
        ghosts += gBright * tint * weight * 0.35;
    }

    // 3. Diffraction ring (halo)
    float haloDist = length(toCenter);
    float haloWeight = 1.0 - smoothstep(0.0, 0.10, abs(haloDist - 0.38));
    vec2 haloUv = uv + stepDir * 0.38;
    vec3 halo = getBright(haloUv) * vec3(0.8, 0.45, 1.0) * haloWeight * 0.28;

    // 4. Central starburst / corona glow
    vec3 brightHere = getBright(uv);
    vec3 starburst = brightHere * vec3(1.0, 0.9, 0.7) * 0.45;

    vec3 flareResult = (streakColor + ghosts + halo + starburst) * u_strength;
    gl_FragColor = vec4(base.rgb + flareResult, base.a);
}
)SKKGLSL";
static const char* kFakeHdr = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    vec3 c = color.rgb;

    // Local unsharp masking for micro-contrast enhancement
    vec2 off = u_invResolution * 1.5;
    vec3 blur = (
        texture2D(u_texture, v_texCoord + vec2( off.x, 0.0)).rgb +
        texture2D(u_texture, v_texCoord + vec2(-off.x, 0.0)).rgb +
        texture2D(u_texture, v_texCoord + vec2(0.0,  off.y)).rgb +
        texture2D(u_texture, v_texCoord + vec2(0.0, -off.y)).rgb
    ) * 0.25;

    // High frequency micro-contrast (kept subtle to avoid haloing/oversharpening).
    vec3 detail = c - blur;
    vec3 sharp = c + detail * (0.45 * u_strength);

    // ACES-inspired Reinhard hybrid tone-mapping curve for expanded dynamic range
    float whitePoint = 1.35;
    vec3 hdr = sharp * (1.0 + sharp / (whitePoint * whitePoint)) / (1.0 + sharp);

    // Shadow recovery & highlight compression
    vec3 shadowLift = max(vec3(0.0), 0.05 * (1.0 - c) * u_strength);
    hdr += shadowLift;

    // Gentle vibrance enhancement on midtones
    float hdrLum = dot(hdr, vec3(0.2126, 0.7152, 0.0722));
    hdr = mix(vec3(hdrLum), hdr, 1.0 + 0.10 * u_strength);

    gl_FragColor = vec4(clamp(mix(c, hdr, u_strength), 0.0, 1.0), color.a);
}
)SKKGLSL";
static const char* kSunset = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    vec3 c = color.rgb;

    // Vertical atmospheric golden-hour gradient
    float gradY = v_texCoord.y;
    vec3 skyTop = vec3(0.58, 0.22, 0.55);     // Twilight dusk purple
    vec3 skyHorizon = vec3(1.0, 0.45, 0.12); // Burning orange sunset
    vec3 skyGround = vec3(0.95, 0.75, 0.35);  // Warm golden amber
    vec3 atmosphericTint = mix(skyGround, mix(skyHorizon, skyTop, smoothstep(0.40, 1.0, gradY)), smoothstep(0.0, 0.55, gradY));

    // Warmth color balance (push reds & ambers, drop cold blues)
    vec3 sunsetColor = c;
    sunsetColor.r = pow(max(sunsetColor.r, 1e-5), 0.88);
    sunsetColor.g = pow(max(sunsetColor.g, 1e-5), 0.94);
    sunsetColor.b = pow(max(sunsetColor.b, 1e-5), 1.25);

    // Soft light / overlay blend with atmospheric sunset tint
    vec3 blended = mix(sunsetColor, sunsetColor * atmosphericTint * 1.35, 0.45);

    // Warm golden highlight glow with soft rolloff to avoid orange channel clipping.
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float highlight = smoothstep(0.55, 1.0, lum);
    blended += vec3(1.0, 0.58, 0.18) * highlight * 0.24;
    blended = blended / (vec3(1.0) + max(blended - vec3(0.85), vec3(0.0)) * 0.65);

    // A wide, low-contrast colour gradient like this one bands easily, so dither
    // it by a fraction of one pixel. This also keeps the gradient tied to the
    // real pixel grid: u_invResolution used to be declared but never sampled, so
    // the driver stripped it and the renderer's uniform lookup failed, which
    // disabled Sunset Atmosphere (and the whole chain it sits in) at runtime.
    vec2 pixel = v_texCoord / max(u_invResolution, vec2(0.00001));
    float dither = fract(sin(dot(pixel, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;

    vec3 graded = clamp(mix(c, blended, u_strength) + dither * u_strength * 0.012, 0.0, 1.0);
    gl_FragColor = vec4(graded, color.a);
}
)SKKGLSL";
static const char* kAscii = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_scale;
varying vec2 v_texCoord;
float glyph(vec2 p, float level) {
    p = floor(p * 5.0);
    float lineA = step(3.0, level) * step(abs(p.x - p.y), 0.1);
    float lineB = step(5.0, level) * step(abs(p.x - (4.0 - p.y)), 0.1);
    float bar = step(1.0, level) * step(abs(p.y - 2.0), 0.1);
    float stem = step(4.0, level) * step(abs(p.x - 2.0), 0.1);
    return clamp(max(max(lineA, lineB), max(bar, stem)), 0.0, 1.0);
}
void main() {
    vec2 grid = vec2(u_scale, u_scale * u_invResolution.x / u_invResolution.y);
    vec2 cell = floor(v_texCoord * grid);
    vec2 local = fract(v_texCoord * grid);
    vec3 source = texture2D(u_texture, (cell + 0.5) / grid).rgb;
    float luma = dot(source, vec3(0.299, 0.587, 0.114));
    float mark = glyph(local, floor(luma * 7.0));
    gl_FragColor = vec4(source * mark, 1.0);
}
)SKKGLSL";
static const char* kCinematicLut = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;
void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    vec3 graded = color.rgb;
    graded = (graded - 0.5) * 1.18 + 0.5;
    float shadows = 1.0 - max(max(graded.r, graded.g), graded.b);
    float highlights = min(max(max(graded.r, graded.g), graded.b), 1.0);
    graded += vec3(-0.05, 0.07, 0.10) * shadows;
    graded += vec3(0.10, 0.035, -0.04) * highlights;
    // No hardcoded vignette here — Vignette pass owns framing to avoid double darkening.
    gl_FragColor = vec4(mix(color.rgb, clamp(graded, 0.0, 1.0), u_strength), color.a);
}
)SKKGLSL";
static const char* kAmbient = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float auroraHash(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float auroraNoise(vec2 p) {
    vec2 cell = floor(p);
    vec2 f = fract(p);
    vec2 weight = f * f * (3.0 - 2.0 * f);
    float a = auroraHash(cell);
    float b = auroraHash(cell + vec2(1.0, 0.0));
    float c = auroraHash(cell + vec2(0.0, 1.0));
    float d = auroraHash(cell + vec2(1.0, 1.0));
    return mix(mix(a, b, weight.x), mix(c, d, weight.x), weight.y);
}

// Three octaves are enough for the soft, low frequency shapes an aurora has,
// and they keep the pass affordable next to the cheap tint it replaces.
float auroraFbm(vec2 p) {
    float sum = 0.0;
    float amplitude = 0.55;
    for (int octave = 0; octave < 3; ++octave) {
        sum += auroraNoise(p) * amplitude;
        p = p * 2.07 + vec2(13.1, 7.7);
        amplitude *= 0.5;
    }
    return sum;
}

// A single vertical curtain: a soft ribbon whose centre is displaced sideways by
// the shared flow field, with thin strands running along its length.
float auroraRibbon(vec2 uv, float flow, float detail, float offset, float width) {
    float sway = (flow - 0.5) * 0.5 + (detail - 0.5) * 0.15;
    float x = (uv.x - 0.5 - offset + sway) / width;
    float ribbon = exp(-x * x * 3.2);
    float strands = 0.4 + 0.6 * smoothstep(0.1, 0.9, detail + 0.22 * sin(uv.y * 9.0 + flow * 6.0));
    return ribbon * strands;
}
void main() {
    vec2 uv = clamp(v_texCoord, 0.0, 1.0);

    float t = u_time * 0.11;
    float flow = auroraFbm(vec2(uv.y * 1.7 - t, t * 0.6));
    float detail = auroraFbm(vec2(uv.x * 2.6 + t * 0.4, uv.y * 5.5 - t * 1.1));

    // Auroras hang from the top of the sky and fade out before the ground.
    float vertical = smoothstep(0.04, 0.62, uv.y);

    // Physically stratified aurora emission spectrum by altitude:
    // lower violet N2+ (~391nm), core green O (557.7nm), upper red O (630nm).
    float emerald = auroraRibbon(uv, flow, detail, -0.22, 0.16);
    float teal = auroraRibbon(uv, flow, detail, 0.05, 0.20);
    float violet = auroraRibbon(uv, flow, detail, 0.30, 0.14);
    float curtainMask = clamp(emerald + teal * 0.85 + violet * 0.75, 0.0, 1.4);

    float lowFringe = 1.0 - smoothstep(0.10, 0.42, uv.y);
    float midCore   = smoothstep(0.12, 0.45, uv.y) * (1.0 - smoothstep(0.68, 0.98, uv.y));
    float highRed   = smoothstep(0.55, 0.95, uv.y);
    vec3 auroraColor = curtainMask * (
        vec3(0.58, 0.24, 1.00) * lowFringe * 0.75 +
        vec3(0.16, 0.98, 0.56) * midCore * 1.10 +
        vec3(0.92, 0.24, 0.32) * highRed * 0.55
    );

    vec4 color = texture2D(u_texture, uv);

    // Bias the aura towards the shadows so it lifts the sky rather than washing
    // out geometry that is already bright.
    float luma = dot(color.rgb, vec3(0.2126, 0.7152, 0.0722));
    float shadowBias = mix(1.0, 0.18, smoothstep(0.35, 0.95, luma));

    // A single noise tap in screen space breaks up gradient banding and keeps
    // the grain locked to the real pixel grid at any render scale.
    vec2 pixel = uv / max(u_invResolution, vec2(0.00001));
    float dither = (auroraHash(pixel) - 0.5) * 0.02;

    vec3 aura = auroraColor * vertical * shadowBias * u_strength * 1.35;
    color.rgb = clamp(color.rgb + aura + dither * u_strength, 0.0, 1.0);
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kMotionBlur = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;
void main() {
    vec2 velocity = vec2(u_strength * 26.0 * u_invResolution.x, 0.0);
    vec4 color = vec4(0.0);
    float totalWeight = 0.0;
    
    // Gaussian-weighted tap distribution for smoother motion blur trails
    color += texture2D(u_texture, v_texCoord - velocity * 4.0) * 0.05;
    color += texture2D(u_texture, v_texCoord - velocity * 3.0) * 0.09;
    color += texture2D(u_texture, v_texCoord - velocity * 2.0) * 0.12;
    color += texture2D(u_texture, v_texCoord - velocity * 1.0) * 0.15;
    color += texture2D(u_texture, v_texCoord) * 0.18;
    color += texture2D(u_texture, v_texCoord + velocity * 1.0) * 0.15;
    color += texture2D(u_texture, v_texCoord + velocity * 2.0) * 0.12;
    color += texture2D(u_texture, v_texCoord + velocity * 3.0) * 0.09;
    color += texture2D(u_texture, v_texCoord + velocity * 4.0) * 0.05;
    
    gl_FragColor = color;
}
)SKKGLSL";
static const char* kColorGrade = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_lut;
uniform float u_brightness;
uniform float u_contrast;
uniform float u_saturation;
uniform float u_temperature;
varying vec2 v_texCoord;

vec3 applyLutTone(vec3 c, float lutIdx) {
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    if (lutIdx < 0.5) { // Vibrant
        c = (c - 0.5) * 1.12 + 0.5;
        c = mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, 1.22);
    } else if (lutIdx < 1.5) { // Teal & Orange
        c += mix(vec3(-0.06, 0.08, 0.10), vec3(0.12, 0.035, -0.05), l);
    } else if (lutIdx < 2.5) { // Warm Film
        c = (c - 0.5) * 1.08 + 0.5 + vec3(0.07, 0.025, -0.03);
    } else if (lutIdx < 3.5) { // Cool Night
        c = (c - 0.5) * 1.16 + 0.5 + vec3(-0.045, 0.015, 0.09);
    } else if (lutIdx < 4.5) { // Pastel
        c = mix(c, vec3(l), 0.24);
        c = c * 0.82 + vec3(0.12, 0.08, 0.14);
    } // mode 5 = Neutral: no hidden contrast/saturation shift
    return c;
}

void main() {
    vec4 color = texture2D(u_texture, v_texCoord);
    vec3 c = color.rgb;
    
    // Smooth transition interpolation if animated LUT is active
    float baseLut = floor(u_lut);
    float nextLut = mod(baseLut + 1.0, 6.0);
    float progress = fract(u_lut);
    
    vec3 c1 = applyLutTone(c, baseLut);
    vec3 c2 = applyLutTone(c, nextLut);
    c = mix(c1, c2, progress);
    
    c = (c - 0.5) * (1.0 + u_contrast) + 0.5 + u_brightness;
    float luminance = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(luminance), c, 1.0 + u_saturation);
    c += vec3(u_temperature, 0.0, -u_temperature);
    gl_FragColor = vec4(clamp(c, 0.0, 1.0), color.a);
}
)SKKGLSL";
static const char* kDeathWarp = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_progress;
uniform float u_centerX;
uniform float u_centerY;
varying vec2 v_texCoord;

void main() {
    vec2 uv = v_texCoord;
    vec2 center = vec2(u_centerX, u_centerY);
    if (center.x <= 0.0 || center.y <= 0.0 || center.x >= 1.0 || center.y >= 1.0) {
        center = vec2(0.5, 0.5);
    }
    
    // Correct aspect ratio for circular shockwave
    float aspect = (u_invResolution.y > 0.00001) ? (u_invResolution.x / u_invResolution.y) : 1.0;
    vec2 diff = uv - center;
    diff.x /= max(aspect, 0.0001);
    float dist = length(diff);
    
    // Expand ring from player outwards (progress: 0.0 -> 1.0)
    float waveRadius = u_progress * 1.35;
    float waveWidth = 0.16;
    float waveDist = abs(dist - waveRadius);
    
    // Smooth bell-curve envelope for the wave
    float envelope = smoothstep(waveWidth, 0.0, waveDist) * (1.0 - u_progress);
    
    // S-curve displacement for a genuine organic ripple/warp
    vec2 dir = normalize(uv - center + vec2(0.00001));
    float disp = sin(clamp(waveDist / waveWidth, 0.0, 1.0) * 3.14159265) * envelope * 0.055;
    
    // Chromatic split along warp direction (Red outward, Blue inward, Green base)
    vec2 uvR = clamp(uv + dir * disp * 1.35, 0.0, 1.0);
    vec2 uvG = clamp(uv + dir * disp * 1.00, 0.0, 1.0);
    vec2 uvB = clamp(uv + dir * disp * 0.65, 0.0, 1.0);
    
    float r = texture2D(u_texture, uvR).r;
    float g = texture2D(u_texture, uvG).g;
    float b = texture2D(u_texture, uvB).b;
    
    // Clean color output: pure geometric distortion & chromatic aberration, no blinding flash
    gl_FragColor = vec4(r, g, b, 1.0);
}
)SKKGLSL";
static const char* kButterCamera = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    vec3 color = src.rgb;

    // Compress contrast toward the mean, then lift the black point so shadows
    // turn milky instead of crushed - the creamy analogue film response.
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    vec3 softened = mix(vec3(luma), color, mix(1.0, 0.82, u_strength));
    vec3 lifted = mix(softened, softened * 0.90 + 0.075, u_strength);

    // Warm amber-white balance.
    vec3 warm = vec3(1.055, 1.012, 0.945);
    vec3 graded = mix(lifted, lifted * warm, u_strength);

    // Dither keyed to the real pixel grid so the lifted blacks do not band on
    // 8-bit output. Gated by strength so the pass is a true no-op at zero.
    float dither = fract(sin(dot(v_texCoord / max(u_invResolution, vec2(0.00001)), vec2(12.9898, 78.233))) * 43758.5453);
    graded += (dither - 0.5) * u_strength / 255.0;

    gl_FragColor = vec4(clamp(graded, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kRaindrop = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

// Three drifting layers of droplet cells. Only some cells spawn a droplet and
// each one offsets the lookup toward its rim, which is what makes the glass
// edge bend light harder than the flat centre.
vec2 dropletRefraction(vec2 uv, float t) {
    vec2 offset = vec2(0.0);
    for (int layer = 0; layer < 3; ++layer) {
        float scale = 7.0 + float(layer) * 6.0;
        vec2 drift = vec2(t * (0.05 + float(layer) * 0.03), -t * (0.11 + float(layer) * 0.05));
        vec2 p = uv * scale + drift;
        vec2 cell = floor(p);
        vec2 local = fract(p) - 0.5;
        float seed = hash(cell + float(layer) * 19.7);
        if (seed > 0.62) {
            vec2 center = (vec2(hash(cell + 1.3), hash(cell + 7.7)) - 0.5) * 0.55;
            vec2 delta = local - center;
            float radius = 0.16 + seed * 0.16;
            float dist = length(delta);
            if (dist < radius) {
                float falloff = 1.0 - dist / radius;
                vec2 dir = dist > 0.0001 ? delta / dist : vec2(0.0);
                offset += dir * falloff * falloff * (0.05 + 0.05 * falloff);
            }
        }
    }
    return offset;
}

void main() {
    vec2 uv = v_texCoord;
    vec2 offset = dropletRefraction(uv, u_time) * u_strength * 4.5;

    // Glass dispersion: red and blue bend slightly differently, scaled to real
    // resolution without inverting the blue channel.
    float dispersion = clamp(u_invResolution.y * 180.0, 0.05, 0.35);
    vec3 color = vec3(0.0);
    color.r = texture2D(u_texture, clamp(uv + offset * (1.0 + dispersion), 0.0, 1.0)).r;
    color.g = texture2D(u_texture, clamp(uv + offset, 0.0, 1.0)).g;
    color.b = texture2D(u_texture, clamp(uv + offset * (1.0 - dispersion), 0.0, 1.0)).b;

    // Wet specular sheen along the droplet rims.
    float sheen = length(offset);
    color += vec3(0.85, 0.92, 1.0) * min(sheen * 3.0, 1.0) * 0.10 * u_strength;

    gl_FragColor = vec4(clamp(color, 0.0, 1.0), texture2D(u_texture, clamp(uv + offset, 0.0, 1.0)).a);
}
)SKKGLSL";
static const char* kFilmPolaroid = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

void main() {
    vec2 uv = v_texCoord;
    vec4 src = texture2D(u_texture, uv);
    vec3 color = src.rgb;

    // Instant-film stock: gently reduced contrast, warm and slightly milky.
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    vec3 stock = mix(vec3(luma), color, 0.86) * 0.94 + 0.045;
    color = mix(color, stock * vec3(1.035, 1.005, 0.955), u_strength);

    // Soft edge vignette - far stronger than the cinematic vignette pass, which
    // is what gives the print its rounded instant-film framing.
    vec2 centered = (uv - 0.5) * 2.0;
    float radius = length(centered * vec2(1.0, 0.94));
    float vignette = smoothstep(1.05, 0.35, radius);
    color *= mix(1.0, 0.62 + 0.38 * vignette, u_strength);

    // Warm light leak bleeding in from the top-right corner.
    float corner = length(uv - vec2(1.02, 1.06));
    float leak = smoothstep(0.78, 0.0, corner);
    color += vec3(1.0, 0.55, 0.22) * leak * 0.16 * u_strength;

    // Animated film grain, keyed to the real pixel grid so the grain size is
    // independent of the render resolution.
    float grain = hash(uv / max(u_invResolution, vec2(0.00001)) + fract(u_time) * 71.3) - 0.5;
    color += grain * 0.055 * u_strength;

    gl_FragColor = vec4(clamp(color, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kFog = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 w = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), w.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), w.x), w.y);
}

float fbm(vec2 p) {
    float value = 0.0;
    float amplitude = 0.5;
    for (int octave = 0; octave < 3; ++octave) {
        value += amplitude * noise(p);
        p *= 2.03;
        amplitude *= 0.5;
    }
    return value;
}

void main() {
    vec2 uv = v_texCoord;
    vec4 src = texture2D(u_texture, uv);
    vec3 color = src.rgb;

    // Drifting haze banks: the domain is warped by a second fbm so the banks
    // curl instead of sliding as a flat sheet.
    vec2 p = uv * vec2(2.6, 1.7);
    p.x += u_time * 0.02;
    float density = fbm(p + fbm(p * 0.6) * 0.5);

    // Haze settles toward the bottom of the frame.
    density *= mix(0.55, 1.0, smoothstep(0.0, 1.0, 1.0 - uv.y));
    float amount = clamp(density * 0.55 * u_strength, 0.0, 0.85);

    // Distance desaturation happens before the fog blends in.
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    vec3 desaturated = mix(color, vec3(luma), amount * 0.5);
    color = mix(desaturated, vec3(0.74, 0.78, 0.82), amount);

    // A touch of grain keeps the haze from banding on 8-bit output.
    float grain = hash(uv / max(u_invResolution, vec2(0.00001))) - 0.5;
    color += grain * 0.012 * u_strength;

    gl_FragColor = vec4(clamp(color, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kDustFilm = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

float noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 w = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), w.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), w.x), w.y);
}

float fbm(vec2 p) {
    float value = 0.0;
    float amplitude = 0.5;
    for (int octave = 0; octave < 3; ++octave) {
        value += amplitude * noise(p);
        p *= 2.03;
        amplitude *= 0.5;
    }
    return value;
}

// Sparse speck field: only cells above the threshold carry a speck, so the dirt
// stays irregular instead of tiling into a visible grid.
float speckField(vec2 p, float threshold) {
    vec2 cell = floor(p);
    vec2 local = fract(p) - 0.5;
    float seed = hash(cell);
    if (seed < threshold) return 0.0;
    vec2 center = (vec2(hash(cell + 3.1), hash(cell + 9.7)) - 0.5) * 0.7;
    float radius = 0.03 + hash(cell + 17.3) * 0.05;
    return smoothstep(radius, 0.0, length(local - center));
}

void main() {
    vec2 uv = v_texCoord;
    vec4 src = texture2D(u_texture, uv);
    vec3 color = src.rgb;

    // Fingerprint grime: slow cloudy mottling, drifting just perceptibly.
    float grime = fbm(uv * vec2(3.4, 2.6) + u_time * 0.004);
    grime = smoothstep(0.45, 0.85, grime);

    // Dust and lint, sized from the real pixel grid so it looks like dirt on the
    // glass rather than screen-space noise.
    vec2 speckUv = (uv / max(u_invResolution, vec2(0.00001))) * 0.028;
    float specks = speckField(speckUv, 0.955) + 0.6 * speckField(speckUv * 2.1 + 31.7, 0.97);

    // Where the grime is thickest it hazes the image and slightly warms it.
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    float grimeAmount = grime * 0.30 * u_strength;
    color = mix(color, mix(color, vec3(luma) * 1.06, 0.55), grimeAmount);

    // Specks scatter a little warm light and block a little more.
    color = mix(color, color * vec3(1.06, 1.02, 0.94), specks * 0.35 * u_strength);
    color -= specks * 0.10 * u_strength;

    gl_FragColor = vec4(clamp(color, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kHalation = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

vec3 brightSample(vec2 uv) {
    vec3 c = texture2D(u_texture, clamp(uv, vec2(0.0), vec2(1.0))).rgb;
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    // Tight highlight gate so halation only hugs true hot spots, not midtones.
    float k = smoothstep(0.70, 0.99, l);
    return c * k;
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    float h = 1.0 / max(u_invResolution.y, 1e-6);
    float r = max(h / 1080.0, 0.5) * 6.0;
    vec2 px = u_invResolution * r;

    vec3 acc = brightSample(v_texCoord + vec2( px.x,  0.0));
    acc += brightSample(v_texCoord + vec2(-px.x,  0.0));
    acc += brightSample(v_texCoord + vec2( 0.0,  px.y));
    acc += brightSample(v_texCoord + vec2( 0.0, -px.y));
    acc += brightSample(v_texCoord + vec2( px.x,  px.y) * 0.7071);
    acc += brightSample(v_texCoord + vec2(-px.x,  px.y) * 0.7071);
    acc += brightSample(v_texCoord + vec2( px.x, -px.y) * 0.7071);
    acc += brightSample(v_texCoord + vec2(-px.x, -px.y) * 0.7071);
    acc *= 0.125;

    // Classic film halation: scattered warm red-orange halo around highlights.
    vec3 tint = acc * vec3(1.0, 0.28, 0.08);
    vec3 outCol = src.rgb + tint * (clamp(u_strength, 0.0, 1.0) * 0.55);
    gl_FragColor = vec4(clamp(outCol, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kAnamorphicStreak = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

vec3 streakTap(vec2 uv) {
    vec3 c = texture2D(u_texture, clamp(uv, vec2(0.0), vec2(1.0))).rgb;
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return c * smoothstep(0.66, 1.0, l);
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    float h = 1.0 / max(u_invResolution.y, 1e-6);
    float stepX = u_invResolution.x * max(h / 1080.0, 0.5) * 14.0;

    vec3 sum = streakTap(v_texCoord) * 0.20;
    sum += (streakTap(v_texCoord + vec2(stepX * 1.0, 0.0)) +
            streakTap(v_texCoord - vec2(stepX * 1.0, 0.0))) * 0.16;
    sum += (streakTap(v_texCoord + vec2(stepX * 2.0, 0.0)) +
            streakTap(v_texCoord - vec2(stepX * 2.0, 0.0))) * 0.12;
    sum += (streakTap(v_texCoord + vec2(stepX * 3.5, 0.0)) +
            streakTap(v_texCoord - vec2(stepX * 3.5, 0.0))) * 0.08;
    sum += (streakTap(v_texCoord + vec2(stepX * 5.5, 0.0)) +
            streakTap(v_texCoord - vec2(stepX * 5.5, 0.0))) * 0.04;

    vec3 anamorphic = mix(sum, sum * vec3(0.38, 0.72, 1.0), 0.60);
    vec3 outCol = src.rgb + anamorphic * (clamp(u_strength, 0.0, 1.0) * 0.68);
    gl_FragColor = vec4(clamp(outCol, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kCaustics = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float causticLayer(vec2 p, float t) {
    vec2 i = p;
    float c = 0.0;
    c += sin(i.x + t + cos(i.y * 1.3 - t * 0.7));
    c += sin(i.y * 1.15 - t * 0.8 + cos(i.x * 1.2 + t * 0.5));
    c += sin((i.x + i.y) * 0.8 + t * 0.6);
    c /= 3.0;
    float ridge = 1.0 - abs(c);
    return ridge * ridge * ridge;
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    float aspect = max(u_invResolution.y, 1e-6) / max(u_invResolution.x, 1e-6);
    vec2 p = v_texCoord * vec2(aspect * 7.5, 7.5);
    float t = u_time * 0.75;

    float c1 = causticLayer(p, t);
    float c2 = causticLayer(p * 1.45 + vec2(2.3, -1.7), -t * 0.6);
    float web = smoothstep(0.45, 0.98, c1 * 0.6 + c2 * 0.55);

    float luma = dot(src.rgb, vec3(0.2126, 0.7152, 0.0722));
    float s = clamp(u_strength, 0.0, 1.0);
    // Beer-Lambert underwater attenuation (red drops out first, blue penetrates deepest)
    // blended with gentle cyan in-scattering so gameplay stays readable.
    vec3 absorption = exp(-vec3(0.55, 0.14, 0.04) * s * 0.75);
    vec3 attenuated = mix(src.rgb * absorption, vec3(0.08, 0.28, 0.42), s * 0.12);
    vec3 light = vec3(0.32, 0.88, 1.0) * web * (0.28 + 0.72 * luma) * (s * 0.40);
    gl_FragColor = vec4(clamp(attenuated + light, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kSpeedLines = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float slHash(float n) {
    return fract(sin(n) * 43758.5453123);
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    float aspect = max(u_invResolution.y, 1e-6) / max(u_invResolution.x, 1e-6);
    vec2 d = (v_texCoord - vec2(0.5)) * vec2(aspect, 1.0);
    float r = length(d);
    float angle = atan(d.y, d.x);

    // Classic stepped anime/manga flicker (~18 fps).
    float stepT = floor(u_time * 18.0);
    float sector = floor((angle + 3.14159265) * 28.0);
    float rnd = slHash(sector * 13.7 + stepT * 7.3);
    float line = smoothstep(0.74, 0.98, rnd);

    // Keep the center completely clear so gameplay stays readable.
    float edgeMask = smoothstep(0.36, 0.76, r);
    float amount = line * edgeMask * clamp(u_strength, 0.0, 1.0) * 0.50;
    vec3 col = mix(src.rgb, vec3(0.95, 0.98, 1.0), amount);
    gl_FragColor = vec4(clamp(col, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kMatrixRain = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_time;
uniform float u_strength;
varying vec2 v_texCoord;

float mxHash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    float luma = dot(src.rgb, vec3(0.2126, 0.7152, 0.0722));
    float s = clamp(u_strength, 0.0, 1.0);

    // Classic green monochrome base modulated by scene brightness.
    vec3 mono = vec3(luma * 0.14, pow(max(luma, 0.0), 0.90) * 1.12, luma * 0.24);

    // Falling glyph columns (aspect-corrected, inspired by Shadertoy Matrix rain).
    float aspect = max(u_invResolution.y, 1e-6) / max(u_invResolution.x, 1e-6);
    vec2 grid = vec2(52.0 * aspect, 42.0);
    vec2 cellUv = v_texCoord * grid;
    vec2 cell = floor(cellUv);
    vec2 f = fract(cellUv);

    float colSpeed = 2.6 + mxHash(vec2(cell.x, 1.7)) * 5.2;
    float colPhase = mxHash(vec2(cell.x, 9.3)) * 40.0;
    float drop = fract((1.0 - cell.y / grid.y) + (u_time * colSpeed + colPhase) / grid.y);
    float tail = pow(max(1.0 - drop, 0.0), 5.0);
    float head = smoothstep(0.05, 0.0, drop);

    // Procedural pseudo-katakana pixel pattern inside each cell.
    vec2 sub = floor(f * vec2(4.0, 5.0));
    float glyphSeed = floor(u_time * 6.0 + mxHash(cell) * 19.0);
    float bit = step(0.46, mxHash(cell * 3.1 + sub + glyphSeed * 0.13));
    float box = step(0.14, f.x) * step(f.x, 0.86) * step(0.12, f.y) * step(f.y, 0.88);
    float glyph = bit * box;

    vec3 rain = vec3(0.06, 0.95, 0.22) * glyph * tail * (0.45 + 0.55 * luma);
    rain += vec3(0.75, 1.0, 0.82) * glyph * head * 0.85;

    vec3 outCol = mix(src.rgb, clamp(mono + rain * 0.72, 0.0, 1.0), s);
    gl_FragColor = vec4(outCol, src.a);
}
)SKKGLSL";
static const char* kCartoon = R"SKKGLSL(
uniform sampler2D u_texture;
uniform vec2 u_invResolution;
uniform float u_strength;
varying vec2 v_texCoord;

float ctLuma(vec2 uv) {
    return dot(texture2D(u_texture, clamp(uv, 0.0, 1.0)).rgb,
               vec3(0.2126, 0.7152, 0.0722));
}

void main() {
    vec4 src = texture2D(u_texture, v_texCoord);
    vec2 px = u_invResolution * max((1.0 / max(u_invResolution.y, 1e-6)) / 1080.0, 0.5);

    // 3x3 Sobel luminance edge detection (Cartoon.fx style).
    float tl = ctLuma(v_texCoord + vec2(-px.x,  px.y));
    float t  = ctLuma(v_texCoord + vec2( 0.0,   px.y));
    float tr = ctLuma(v_texCoord + vec2( px.x,  px.y));
    float l  = ctLuma(v_texCoord + vec2(-px.x,  0.0));
    float r  = ctLuma(v_texCoord + vec2( px.x,  0.0));
    float bl = ctLuma(v_texCoord + vec2(-px.x, -px.y));
    float b  = ctLuma(v_texCoord + vec2( 0.0,  -px.y));
    float br = ctLuma(v_texCoord + vec2( px.x, -px.y));

    float gx = -tl - 2.0 * l - bl + tr + 2.0 * r + br;
    float gy = -tl - 2.0 * t - tr + bl + 2.0 * b + br;
    float edge = smoothstep(0.16, 0.44, sqrt(gx * gx + gy * gy));

    // Gentle cel-shading quantization (keeps GD vibrant and readable).
    vec3 cel = floor(src.rgb * 7.0 + 0.5) / 7.0;
    float s = clamp(u_strength, 0.0, 1.0);
    vec3 col = mix(src.rgb, cel, s * 0.42);
    col *= 1.0 - edge * s * 0.85;
    gl_FragColor = vec4(clamp(col, 0.0, 1.0), src.a);
}
)SKKGLSL";
static const char* kPresent = R"SKKGLSL(
uniform sampler2D u_texture;
varying vec2 v_texCoord;
void main() {
    gl_FragColor = texture2D(u_texture, v_texCoord);
}
)SKKGLSL";
static const char* kOverlayExclude = R"SKKGLSL(
uniform sampler2D u_texture;
uniform sampler2D u_full;
uniform sampler2D u_base;
varying vec2 v_texCoord;
void main() {
    vec4 processed = texture2D(u_texture, v_texCoord);
    vec3 full = texture2D(u_full, v_texCoord).rgb;
    vec3 base = texture2D(u_base, v_texCoord).rgb;
    vec3 d = abs(full - base);
    float m = max(max(d.r, d.g), d.b);
    float cover = smoothstep(0.002, 0.03, m);
    gl_FragColor = vec4(mix(processed.rgb, full, cover), processed.a);
}
)SKKGLSL";
static const char* kCompareMix = R"SKKGLSL(
uniform sampler2D u_texture;
uniform sampler2D u_orig;
uniform vec2 u_invResolution;
uniform float u_strength;
uniform float u_compare;
uniform float u_comparePos;
uniform float u_compareShape;
uniform float u_compareAngle;
varying vec2 v_texCoord;

// Jorge Jimenez Interleaved Gradient Noise (1-LSB anti-banding dither).
float ign(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
    vec4 proc = texture2D(u_texture, v_texCoord);
    vec3 orig = texture2D(u_orig, v_texCoord).rgb;
    vec3 graded = mix(orig, proc.rgb, clamp(u_strength, 0.0, 1.0));
    vec3 outCol = graded;
    if (u_compare > 0.5) {
        vec2 res = vec2(1.0 / max(u_invResolution.x, 1e-6),
                        1.0 / max(u_invResolution.y, 1e-6));
        vec2 p = gl_FragCoord.xy - 0.5 * res;
        float rad = u_compareAngle * 0.01745329251;
        float ca = cos(rad);
        float sa = sin(rad);
        vec2 rotP = vec2(ca * p.x + sa * p.y, -sa * p.x + ca * p.y);
        float sd = 0.0;
        if (u_compareShape < 0.5) {
            // 0: Line (rotated by angle; 0 deg = vertical, 90 deg = horizontal)
            float maxProj = 0.5 * (abs(ca) * res.x + abs(sa) * res.y);
            float thresh = (u_comparePos * 2.0 - 1.0) * maxProj;
            sd = rotP.x - thresh;
        } else if (u_compareShape < 1.5) {
            // 1: Circle (iris reveal from center)
            float maxR = 0.5 * length(res);
            sd = length(p) - u_comparePos * maxR;
        } else if (u_compareShape < 2.5) {
            // 2: Box (rotated square reveal)
            vec2 q = abs(rotP);
            float halfSide = u_comparePos * (0.5 * max(res.x, res.y));
            sd = max(q.x, q.y) - halfSide;
        } else {
            // 3: Diamond (rotated L1 reveal)
            float halfDiag = u_comparePos * (0.5 * (res.x + res.y));
            sd = ((abs(rotP.x) + abs(rotP.y)) - halfDiag) * 0.70710678;
        }
        // Anti-aliased transition (< 0 = Before/orig, > 0 = After/graded)
        float mask = smoothstep(-0.6, 0.6, sd);
        outCol = mix(orig, graded, mask);
        // Crisp 2px anti-aliased white divider line
        float line = smoothstep(1.3, 0.25, abs(sd));
        outCol = mix(outCol, vec3(1.0), line * 0.82);
    }
    // Subtle 1-LSB IGN dither eliminates 8-bit banding on smooth gradients/fog.
    outCol += (ign(gl_FragCoord.xy) - 0.5) / 255.0;
    gl_FragColor = vec4(clamp(outCol, 0.0, 1.0), proc.a);
}
)SKKGLSL";
}
}
}
}
