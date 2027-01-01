#pragma once

namespace edf::native {
// Compiled with the local copy of PostEffect. Both paths use EDF's adapted
// exposure and bloom buffers. This draw precedes the HUD and display gamma.
inline constexpr char kRemasterPost[] = R"hlsl(
float edf_Remaster;

float edf_Luma(float3 v) { return dot(v, float3(.2126, .7152, .0722)); }

// Work on the HDR samples. A curve after PS_Bloom would already have lost
// separation between road paint, concrete and specular highlights.
float3 edf_Expose(float2 uv, float scale) {
  float3 x = max(0.0, tex2D(m_DiffuseTexture0_Sampler, uv).rgb) * scale;
  float3 y = x * (1.04 + .32*x);
  return y / (.96 + y);
}

float4 edf_RemasteredScene(VS_OUTPUT p) : SV_Target {
  float2 uv = p.UV0.xy;
  float2 pixel = abs(ddx(uv)) + abs(ddy(uv));
  [branch] if (edf_Remaster < .5) return PS_Bloom(p);

  float tone = tex2D(m_Tone_Sampler, float2(0,0)).r;
  float exposure = g_PostEffect_MiddleGray / max(tone + .001, .001);
  float2 dx = float2(pixel.x,0), dy = float2(0,pixel.y);
  float2 lo = pixel*.5, hi = 1-lo;
  float3 c = edf_Expose(uv, exposure);
  float3 n = edf_Expose(max(lo, uv-dy), exposure);
  float3 s = edf_Expose(min(hi, uv+dy), exposure);
  float3 w = edf_Expose(max(lo, uv-dx), exposure);
  float3 e = edf_Expose(min(hi, uv+dx), exposure);
  float l = edf_Luma(c);
  float4 y = float4(edf_Luma(n), edf_Luma(s), edf_Luma(w), edf_Luma(e));
  float low = min(l, min(min(y.x, y.y), min(y.z, y.w)));
  float high = max(l, max(max(y.x, y.y), max(y.z, y.w)));
  float span = high - low;

  // Estimate a tangent to the edge. Limit subpixel smoothing at thin
  // geometry and suppress high frequency specular noise on nearby asphalt.
  float edge = smoothstep(max(.035, .11*high), max(.105, .29*high), span);
  float2 tangent = float2(y.x - y.y, y.w - y.z);
  tangent *= rsqrt(max(1e-5, dot(tangent,tangent)));
  float2 offset = tangent * pixel * .88;
  float3 along = (edf_Expose(clamp(uv + offset,lo,hi), exposure)
                + edf_Expose(clamp(uv - offset,lo,hi), exposure)) * .5;
  float3 average = (n+s+w+e) * .25;
  float isolation = smoothstep(.20, .86, abs(l-edf_Luma(average)) / max(.018,span));
  float3 rgb = lerp(c, along, edge * .61);
  rgb = lerp(rgb, average, isolation * lerp(.50,.24,edge));

  // Small amounts of detail only on smooth slopes, never on an isolated
  // glint or across a silhouette. Keep the result inside the local gamut.
  float3 lower = min(c, min(min(n,s), min(w,e)));
  float3 upper = max(c, max(max(n,s), max(w,e)));
  rgb = clamp(rgb + (c-average)*.18*(1-edge)*(1-isolation),lower,upper);

  // Blend the original bloom through the shoulder, leaving room for bright
  // emissive effects. The game supplies its own blur, even at custom sizes.
  float3 glow = max(0, tex2D(m_DiffuseTexture1_Sampler, uv).rgb);
  rgb += (1-rgb) * glow / (glow + 3.8);

  // Split toning with a cool ambient and warmer sunlight. Preserve black,
  // avoid shifting saturated enemy effects and leave neutrals near white.
  float v = edf_Luma(rgb);
  float chroma = max(rgb.r,max(rgb.g,rgb.b)) - min(rgb.r,min(rgb.g,rgb.b));
  float neutral = 1 - saturate(1.7 * chroma);
  float weight = 4*v*(1-v);
  rgb += .16 * (rgb-v) * neutral;
  rgb += lerp(float3(-.014,.008,.028), float3(.031,.010,-.020),
              smoothstep(.16,.68,v)) * weight * neutral;
  rgb += .094*weight*(v-.37);
  return float4(saturate(rgb),1);
}
)hlsl";
}  // namespace edf::native
