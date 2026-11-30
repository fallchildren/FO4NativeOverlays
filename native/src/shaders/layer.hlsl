// NativeOverlays shader adaptation/additions: Copyright (c) 2026 fallchildren.
// This shader is distributed under LGPL-2.1; see runtime LICENSES.txt or
// third_party/toadstorm-rainyglass/LICENSE in the source distribution.
// Includes modified RainyGlassShader math, Copyright (c) Toadstorm:
// https://github.com/toadstorm/RainyGlassShader
// Upstream revision: a9f08a4242dbfcf5f74a20cec3b2319feaaf686b.
// Modified 2026-11-27/28: standalone D3D11 port, private scene sampling,
// weather/cover integration, layered glass/material rendering and native NV.
// No Unity runtime is included. These notices do not change shader behaviour.
//
// Overlay layer shader with optional linear RGB tangent-space normal lighting.
//
// Compiled at runtime with D3DCompile, so authors and developers can edit it
// without a shader toolchain. That matches how the rest of this project treats
// data: the overlay definition is hot reloadable and so is the shader.

#define NATIVE_OVERLAYS_GLASS_ABI 3

struct VSOut
{
	float4 pos : SV_POSITION;
	float2 uv  : TEXCOORD0;
};

// Rect is (x, y, w, h) in NDC, top-left origin: -1,-1 is the top-left corner.
// Deriving the quad from a constant buffer rather than vertex data keeps this to
// a single draw call with no vertex buffer to manage or restore.
cbuffer Quad : register(b0)
{
	float4 rect;       // x, y, w, h in top-left-origin NDC (-1..1)
	float2 uvScale;    // usually 1,1; used for the oversized padding
	float2 uvOffset;   // usually 0,0
	float4 tint;       // rgb tint, a = layer opacity
	float4 params;     // x = 1 when the target is linear and needs gamma decode,
	                   // y = seconds since start, z = script tint enabled,
	                   // w = material G is independent specular strength
	float4 transform;  // x = roll radians, y = viewport aspect
	float4 scriptParams; // Papyrus params 0..3; RGB is authored in sRGB
	float4 timing;     // x = seconds, y = frame count, z = overlay alpha,
	                   // w = active effect index (see the switch in PSMain)
	float4 surface;    // x = normal map enabled, y = normal strength,
	                   // z = scalar roughness fallback, w = material map enabled
	float4 breathing;  // film, max opacity, layer eligibility, phase
	float4 keyDirection, fillDirection; // screen-local XYZ, +Y up, +Z viewer
	float4 keyColor, fillColor, interiorAmbient; // per-instance linear RGB
	float4 glass; // enabled, tint strength, wetness, max refraction pixels
	float4 scene; // inverse source size XY, scene ready, source-image aspect
	float4 wet;   // rain clock, arrival rate, environment gain, reserved
};

// Evaluated night-vision parameters, PS b2. Unbound the block reads zero, so
// grading is skipped and the accepted path is unchanged.
cbuffer NightVision : register(b2)
{
	float4 nvTint;     // rgb evaluated tint, a evaluated tint strength
	float4 nvGrading;  // x brightness, y contrast, z saturation
	float4 nvAdd;      // reserved, zero: native folds scalar parameter adds into grading
	float4 nvControl;  // x enabled, y pass mode (0 artwork / 1 world), z age, w A/B mode
};

// Engine-derived lighting, separate PS register. When control.x is zero the
// entire block below is skipped and shading is bit-identical to the accepted
// rig. Nothing here changes Quad's 272-byte ABI.
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
cbuffer Environment : register(b1)
{
	float4 envAmbient[3];      // pow(max(dot(xyz, Nworld) + w, 0), 2.2)
	float4 envViewToWorld[3];  // camera right, up, toward viewer
	float4 envSunDirection;    // view space, toward the sun
	float4 envSunColor;        // linear rgb, decoded engine diffuse * dimmer
	float4 envLightPosition[4];// view space xyz, radius w
	float4 envLightColor[4];   // linear rgb, specular weight w
	float4 envLightFalloff[4]; // native constant, scalar, exponent
	float4 envControl;         // enabled, count, sun present, specular from map
	float4 envAmbientGain;     // additive ambient scale, reserved
};
#endif

// Effect indices, kept in step with native/src/Effects.h.
#define FX_NONE          0
#define FX_RIPPLE        1
#define FX_SCANLINE      2
#define FX_VIGNETTE      3
#define FX_CHROMATIC     4
#define FX_HEATHAZE      5
#define FX_CRACKS        6
#define FX_NIGHTVISION   7
#define FX_COUNT         8

VSOut VSMain(uint id : SV_VertexID)
{
	// Two triangles as a strip.
	static const float2 corners[4] =
	{
		float2(0.0, 0.0),
		float2(1.0, 0.0),
		float2(0.0, 1.0),
		float2(1.0, 1.0),
	};

	const float2 c = corners[id];

	// rect is in top-left-origin NDC y, where -1 is the top edge and +1 the
	// bottom. That is the natural way to think about screen placement, but
	// D3D clip space has +1 at the top, so y is negated here. Doing it in one
	// place keeps every anchor and both draw points consistent.
	float ndcY = -(rect.y + c.y * rect.w);

	VSOut o;
	float2 centre = float2(rect.x + rect.z * 0.5, -(rect.y + rect.w * 0.5));
	float2 p = float2(rect.x + c.x * rect.z, ndcY) - centre;
	// Rotate in pixel-proportional space, not stretched NDC coordinates.
	p.x *= transform.y;
	float s = sin(transform.x), co = cos(transform.x);
	p = float2(co * p.x - s * p.y, s * p.x + co * p.y);
	p.x /= transform.y;
	o.pos = float4(centre + p, 0.0, 1.0);
	o.uv  = c * uvScale + uvOffset;
	return o;
}

Texture2D    layer  : register(t0);
Texture2D    normalMap : register(t1); // glass: Toadstorm droplets data; other layers: normal map
Texture2D    sceneColour : register(t3); // private copy of current pre-HUD composition
Texture2D    materialMap : register(t2); // glass: Toadstorm rivulets data; other layers: roughness R
SamplerState sample : register(s0);

// Textures are authored in sRGB. The engine's HUD target is R11G11B10_FLOAT,
// which is linear: writing sRGB values straight in makes everything read far
// too bright once the frame is tonemapped. Decode to linear when asked.
float3 SrgbToLinear(float3 c)
{
	return (c <= 0.04045) ? (c / 12.92)
	                      : pow(max((c + 0.055) / 1.055, 0.0), 2.4);
}

// Cheap hash for grain and noise, no texture needed.
float Hash(float2 p)
{
	return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453);
}

// Rain maps repeat in the Unity original. The compositor sampler clamps, so
// wrap explicitly but derive LOD from the unwrapped coordinates (frac seams
// otherwise select very coarse mips and erase the fine rivulet normals).
float4 SampleRainMap(Texture2D map, float2 uv)
{
	return map.SampleGrad(sample, frac(uv), ddx(uv), ddy(uv));
}
float DropMask(float4 d, float strength)
{
	float strike = frac((d.b * 2.0 - 1.0) + wet.x * 0.30);
	return saturate(ceil((d.a - strike - (1.0 - strength)) / max(strength, 1e-4)));
}

float3 LinearToSrgb(float3 c)
{
	return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 0.0), 1.0 / 2.4) - 0.055;
}

// Grade a display-encoded proxy of the selected pre-HUD scene: contrast's 0.5
// pivot is not a linear-light pivot. Encode/decode linear targets around grading.
// This transfer is NOT HDR tone mapping or a reproduction of engine adaptation.
float3 ApplyNightVisionDisplay(float3 colour)
{
	if (nvControl.x < 0.5) return colour;
	float luma = dot(colour, float3(0.299, 0.587, 0.114));
	colour = lerp(luma.xxx, colour, nvGrading.z);
	colour *= nvGrading.x;
	colour = (colour - 0.5) * nvGrading.y + 0.5;
	// The engine tints multiplicatively: a full-strength tint scales the image
	// towards the tint hue and keeps its detail. Lerping to the tint colour
	// instead would flatten the whole frame to one colour.
	colour *= lerp(float3(1.0, 1.0, 1.0), nvTint.rgb, saturate(nvTint.a));
	return max(colour, 0.0);
}

float3 ApplyNightVision(float3 colour, bool linearTarget)
{
	if (nvControl.x < 0.5) return colour;
	float activation = saturate(nvTint.a);
	// Exact neutral fade endpoint: no lossy packed-HDR transfer round-trip.
	if (activation <= 0.0 && all(nvGrading.xyz == float3(1.0, 1.0, 1.0))) return colour;
	float3 display = linearTarget ? LinearToSrgb(max(colour, 0.0)) : colour;
	if (activation > 0.0) {
		// Original low-light response, world pass only. Small signals get up to
		// +25% linear gain; the white-preserving shoulder avoids boosting an
		// already bright scene into a flat field. Black remains exactly black.
		float gain = lerp(1.0, 1.25, activation);
		float3 light = linearTarget ? max(colour, 0.0) : SrgbToLinear(max(colour, 0.0));
		light = light * gain / (1.0 + light * (gain - 1.0));
		display = LinearToSrgb(light);
		// Mild display-space shadow lift BEFORE source contrast and tint so
		// source colour ratios survive and low values can clear the contrast
		// pivot. Both enhancements follow evaluated tint strength on fade-out.
		display = pow(max(display, 0.0), 1.0 / lerp(1.0, 1.10, activation));
	}
	display = ApplyNightVisionDisplay(display);
	return linearTarget ? SrgbToLinear(saturate(display)) : display;
}


float4 GlassComposite(VSOut i, float aperture)
{
	float mask = saturate(aperture) * saturate(tint.a);
	float3 colour = params.z > 0.5 ? saturate(scriptParams.rgb) : float3(1.0, 1.0, 1.0);
	// Normalize hue so Bright/white is nearly clear, not neutral grey fog.
	colour /= max(max(colour.r, max(colour.g, colour.b)), 1e-4);
	float3 transmission = lerp(float3(1.0, 1.0, 1.0), SrgbToLinear(colour), glass.y);
	if (scene.z < 0.5) {
		// Dry glass/fail-soft path uses dst *= srcRGB. Identity outside aperture.
		// A transmission factor, not a colour: NV grading does not apply here.
		float3 factor = lerp(float3(1.0, 1.0, 1.0), transmission, mask);
		return float4(params.x > 0.5 ? factor : LinearToSrgb(factor), 0.0);
	}
	if (mask <= 1e-5) return float4(0.0, 0.0, 0.0, 0.0);
	// Toadstorm RainyGlassShader (LGPL-2.1): authored droplet/rivulet data maps.
	// Original source/assets: third_party/toadstorm-rainyglass. This HLSL
	// adaptation is derived from that LGPL code; retain notices and source.
	if (surface.x < 0.5 || surface.w < 0.5) {
		float3 bg = sceneColour.Sample(sample, i.pos.xy * scene.xy).rgb;
		if (params.x < 0.5) bg = SrgbToLinear(saturate(bg));
		float3 plain = max(bg, 0.0) * transmission;
		if (params.x < 0.5) plain = LinearToSrgb(plain);
		return float4(plain * mask, mask);
	}
	float strength = saturate(glass.z);
	float2 uv = i.uv * float2(scene.w, 1.0) * 0.30;
	// Original droplet erosion, with _DropletsGravity = 0: no moving groups.
	float4 droplets = SampleRainMap(normalMap, uv);
	float dropletMask = DropMask(droplets, strength);
	float fade = saturate(glass.z) * saturate(wet.y * 5.0);
	float2 dropNormal = (droplets.rg * 2.0 - 1.0) * dropletMask * fade;

	// RainScrollerShader.shader surf(): same UV scale for BOTH maps, original
	// BA remap, dual-rest phases, squared triangle blend and _RivuletSpeed=.2.
	// Only the Y displacement is inverted: image UVs here run down, Unity's up.
	float4 rivulets = SampleRainMap(materialMap, uv);
	float2 flow = lerp(float2(-0.1, 0.0), float2(0.1, 3.0), rivulets.ba);
	flow.y = -flow.y;
	float t = wet.x * 0.23;
	float rest1 = t - floor(t + 0.5) + 0.5;
	float rest2 = (t + 0.5) - floor(t + 1.0) + 0.5;
	float bias = pow(abs(2.0 * (t - floor(t + 0.5))), 2.0);
	float2 flowShift = float2(0.0, -wet.x * 0.2);
	float4 rivA = SampleRainMap(materialMap, uv + flow * rest1 + flowShift);
	float4 rivB = SampleRainMap(materialMap, uv + flow * rest2 + flowShift);
	float4 rivuletsBlend = lerp(rivA, rivB, bias);
	float2 rivuletNormal = (rivuletsBlend.rg * 2.0 - 1.0) * strength * fade;

	float2 normal = dropNormal + rivuletNormal;
	// Unity's Standard transparent surface contributes a small dielectric
	// specular. Keep only that highlight; no baked lighting/environment map.
	float3 waterNormal = normalize(float3(dropNormal + rivuletNormal, 1.0));
	float3 lightDir = normalize(float3(-0.35, -0.55, 0.75));
	float3 halfDir = normalize(lightDir + float3(0.0, 0.0, 1.0));
	float gloss = pow(saturate(dot(waterNormal, halfDir)), 32.0) * saturate(length(dropNormal + rivuletNormal) * 1.5) * strength;
	float sn = sin(transform.x), cs = cos(transform.x);
	normal = float2(cs * normal.x + sn * normal.y, -sn * normal.x + cs * normal.y);
	// The authored Toadstorm normals are intentionally small (roughly +/-0.2).
	// Scale them into the accepted pixel-space refraction budget rather than
	// treating them like the old normalized procedural normal.
	float2 sourceUV = i.pos.xy * scene.xy + normal * (4.0 * glass.w) * scene.xy;
	sourceUV = clamp(sourceUV, scene.xy * 0.5, 1.0 - scene.xy * 0.5);
	float3 background = sceneColour.Sample(sample, sourceUV).rgb;
	if (params.x < 0.5) background = SrgbToLinear(saturate(background));
	float3 result = max(background, 0.0) * transmission;
	// Reflections need illumination: no artificial highlight floor in darkness.
	result += gloss * 0.10 * saturate(wet.z);
	if (params.x < 0.5) result = LinearToSrgb(result);
	return float4(max(result, 0.0) * mask, mask); // captured world was graded once already
}

float4 PSMain(VSOut i) : SV_TARGET
{
	// Dedicated lens night-vision pass (nvControl.y = 1): grade the world the
	// viewer sees through the lens, not the visor artwork drawn on top of it.
	// Without a private scene copy the renderer never submits this pass, so the
	// original fullscreen contribution stays in place.
	if (nvControl.x > 0.5 && nvControl.y > 0.5) {
		float3 world = sceneColour.Sample(sample, i.uv).rgb;
		// Diagnostic A/B modes selected by the control file.
		if (nvControl.w > 2.5) {                                          // split A/B
			// Left half: sampled world untouched. Right half: graded result.
			if (i.uv.x < 0.5) return float4(world, 1.0);
			float3 g = ApplyNightVision(max(world, 0.0), params.x > 0.5);
			return float4(lerp(g, float3(0.0, 0.6, 0.9), step(0.995, frac(i.uv.y * 40.0))), 1.0);
		}
		if (nvControl.w > 1.5) return float4(0.18, 0.18, 0.18, 1.0);      // pass writes?
		if (nvControl.w > 0.5) return float4(world, 1.0); // raw/bootstrap, no grading
		float3 graded = ApplyNightVision(max(world, 0.0), params.x > 0.5);
		return float4(graded, 1.0);
	}

	const float  t     = timing.x;
	const float  fx    = timing.w;
	const float2 uv0   = i.uv;
	float2 uv = uv0;

	// --- distortion effects, applied before sampling -----------------------
	if (fx > FX_RIPPLE - 0.5 && fx < FX_RIPPLE + 0.5) {
		// Horizontal wobble travelling up the screen.
		uv.x += sin(uv.y * 12.0 + t * 2.0) * 0.04;
	} else if (fx > FX_HEATHAZE - 0.5 && fx < FX_HEATHAZE + 0.5) {
		// Layered sine noise, no coherent direction: reads as rising heat.
		uv.x += sin(uv.y * 40.0 + t * 3.0) * 0.003
		      + sin(uv.y * 17.0 - t * 1.7) * 0.002;
		uv.y += sin(uv.x * 23.0 + t * 2.3) * 0.0015;
	} else if (fx > FX_CHROMATIC - 0.5 && fx < FX_CHROMATIC + 0.5) {
		// Handled after sampling, needs three taps.
	}

	float4 c = layer.Sample(sample, uv);
	if (glass.x > 0.5) return GlassComposite(i, c.a);
	// Dedicated glass-attached film: no scene sampling, so this is haze, not blur.
	// The carrier alpha supplies the aperture/lower-edge mask. Only eligible
	// layers consume breathing state; physical structure is untouched.
	if (breathing.z > 0.5) {
		// Stronger exhale film. The pattern breathes with the phase and the
		// 4x gain makes the condensation readable instead of a faint veil.
		float mottling = 0.68 + 0.22 * sin(uv.x * 47.0 + sin(uv.y * 31.0))
			+ 0.10 * sin(uv.y * 83.0 + uv.x * 19.0 + breathing.w * 6.2831853);
		c.a *= saturate(breathing.x * breathing.y * mottling * 4.0);
	}

	// --- chromatic aberration ----------------------------------------------
	if (fx > FX_CHROMATIC - 0.5 && fx < FX_CHROMATIC + 0.5) {
		// Offset grows towards the edges, which is how real lens fringing looks.
		float2 dir = uv0 - 0.5;
		float amt = dot(dir, dir) * 0.012;
		c.r = layer.Sample(sample, uv0 + dir * amt).r;
		c.b = layer.Sample(sample, uv0 - dir * amt).b;
	}

	// Tint only opted-in layers, before converting the authored colour to linear.
	if (params.z > 0.5) {
		c.rgb *= saturate(scriptParams.rgb);
	}
	if (params.x > 0.5) {
		c.rgb = SrgbToLinear(c.rgb);
	}

	c.a *= tint.a;
	// Legacy/unlit layers retain their old RGB multiplier. Normal-lit surfaces
	// apply environmental gain only to ambient, not powered interior lights.
	if (surface.x < 0.5) c.rgb *= tint.rgb;

	// Per-instance interior rig, not automatic environmental light sampling.
	// Local lights and ambient remain independent; no light changes coverage.
	if (surface.x > 0.5) {
		// Reconstruct +Z so BC5 XY maps and RGB maps share one convention.
		float2 normalXY = normalMap.Sample(sample, uv).xy * 2.0 - 1.0;
		float3 n = float3(normalXY, sqrt(saturate(1.0 - dot(normalXY, normalXY))));
		n.xy *= surface.y;
		n.z = max(n.z, 1e-4); // flat normal at strength 0, even for malformed/grazing XY
		n = normalize(n);
		float sn = sin(transform.x), cs = cos(transform.x);
		n.xy = float2(cs * n.x - sn * n.y, sn * n.x + cs * n.y);
		float3 key = normalize(keyDirection.xyz);
		float3 fill = normalize(fillDirection.xyz);
		float3 gain = interiorAmbient.rgb * tint.rgb + max(0.0, dot(n, key)) * keyColor.rgb
			+ max(0.0, dot(n, fill)) * fillColor.rgb;
		float3 halfDir = key + float3(0.0, 0.0, 1.0);
		halfDir *= rsqrt(max(dot(halfDir, halfDir), 1e-6));
		float2 materialData = surface.w > 0.5 ? materialMap.Sample(sample, uv).rg : float2(surface.z, 1.0);
		float roughness = surface.w > 0.5 ? clamp(materialData.r, 0.04, 1.0) : surface.z;
		float exponent = lerp(96.0, 8.0, roughness);
		float keySpec = pow(max(0.0, dot(n, halfDir)), exponent) * step(0.0001, dot(n, key));
		float3 fillHalf = fill + float3(0.0, 0.0, 1.0);
		fillHalf *= rsqrt(max(dot(fillHalf, fillHalf), 1e-6));
		float fillSpec = pow(max(0.0, dot(n, fillHalf)), exponent) * step(0.0001, dot(n, fill));
		// Independent specular strength: R is roughness, G is an authored
		// weight when the map actually has a second channel. The installed BC4
		// maps leave params.w at zero, so this stays exactly 1.0.
		float specularWeight = 1.0;
		if (surface.w > 0.5 && params.w > 0.5)
			specularWeight = saturate(materialData.g);
		float3 highlights = (keySpec * keyColor.rgb + fillSpec * fillColor.rgb)
			* (1.0 - roughness) * 0.08 * specularWeight;
		float3 linearColour = params.x > 0.5 ? c.rgb : SrgbToLinear(saturate(c.rgb));
		linearColour = linearColour * gain + highlights;

#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
		if (envControl.x > 0.5) {
			// Engine ambient is a directional term, not a scalar: each channel
			// is its own plane evaluated at the world normal. It is additive
			// and bounded so the authored rig stays readable.
			float3 worldNormal = n.x * envViewToWorld[0].xyz
				+ n.y * envViewToWorld[1].xyz + n.z * envViewToWorld[2].xyz;
			float3 ambient;
			[unroll] for (int ch = 0; ch < 3; ++ch)
				ambient[ch] = pow(saturate(dot(envAmbient[ch].xyz, worldNormal) + envAmbient[ch].w), 2.2);
			float3 albedo = params.x > 0.5 ? saturate(c.rgb) : SrgbToLinear(saturate(c.rgb));
			linearColour += albedo * tint.rgb * ambient * envAmbientGain.x;

			float3 view = float3(0.0, 0.0, 1.0);
			float alpha = max(roughness * roughness, 1e-3);
			float3 f0 = 0.04;
			float3 specular = 0.0;

			if (envControl.z > 0.5) {
				float3 l = normalize(envSunDirection.xyz);
				float ndl = saturate(dot(n, l));
				if (ndl > 0.0) {
					float3 h = normalize(l + view);
					float ndh = saturate(dot(n, h));
					float d = ndh * ndh * (alpha * alpha - 1.0) + 1.0;
					float distribution = alpha * alpha / (3.14159265 * d * d);
					float vis = 0.5 / max(ndl + sqrt(max(ndl * ndl * (1.0 - alpha) + alpha, 1e-5)), 1e-5);
					float3 fresnel = (f0 + (1.0 - f0) * pow(saturate(1.0 - saturate(dot(h, view))), 5.0)) * specularWeight;
					specular += min(distribution * vis * fresnel * ndl, 8.0) * envSunColor.rgb;
					linearColour += albedo * envSunColor.rgb * ndl;
				}
			}

			[unroll] for (uint li = 0; li < 4; ++li) {
				if (li >= (uint)envControl.y) break;
				float3 offset = envLightPosition[li].xyz;
				float distance = length(offset);
				float radius = max(envLightPosition[li].w, 1e-3);
				if (distance >= radius) continue;
				float x = saturate(distance / radius);
				float shaped = saturate(envLightFalloff[li].x
					+ envLightFalloff[li].y * pow(x, max(envLightFalloff[li].z, 0.0)));
				float attenuation = pow(1.0 - shaped, 2.2);
				if (attenuation <= 0.0) continue;
				float3 l = offset / max(distance, 1e-4);
				float ndl = saturate(dot(n, l));
				float3 radiance = envLightColor[li].rgb * attenuation;
				linearColour += albedo * radiance * ndl;
				if (ndl > 0.0) {
					float3 h = normalize(l + view);
					float ndh = saturate(dot(n, h));
					float d = ndh * ndh * (alpha * alpha - 1.0) + 1.0;
					float distribution = alpha * alpha / (3.14159265 * d * d);
					float vis = 0.5 / max(ndl + sqrt(max(ndl * ndl * (1.0 - alpha) + alpha, 1e-5)), 1e-5);
					float3 fresnel = (f0 + (1.0 - f0) * pow(saturate(1.0 - saturate(dot(h, view))), 5.0)) * specularWeight;
					specular += min(distribution * vis * fresnel * ndl, 8.0) * envLightColor[li].w
						* radiance;
				}
			}
			linearColour += min(specular, 8.0);
		}
#endif
		float3 encoded = linearColour <= 0.0031308 ? linearColour * 12.92
			: 1.055 * pow(max(linearColour, 0.0), 1.0 / 2.4) - 0.055;
		c.rgb = params.x > 0.5 ? linearColour : encoded;
	}

	// --- post effects, applied after tint ----------------------------------
	if (fx > FX_SCANLINE - 0.5 && fx < FX_SCANLINE + 0.5) {
		// Fine horizontal lines, slowly drifting, plus a faint flicker.
		// NB: 'line' is a reserved word in HLSL and cannot be an identifier.
		float scan = sin((uv0.y * 1080.0 + t * 8.0) * 3.14159) * 0.5 + 0.5;
		c.rgb *= lerp(0.72, 1.0, scan);
		c.rgb *= 0.96 + 0.04 * sin(t * 60.0);
	} else if (fx > FX_VIGNETTE - 0.5 && fx < FX_VIGNETTE + 0.5) {
		// Darken towards the corners, breathing slightly.
		float2 d = uv0 - 0.5;
		float r = length(d) * 1.42;
		float v = saturate(1.0 - pow(r, 2.2) * (0.75 + 0.05 * sin(t * 1.3)));
		c.rgb *= v;
	} else if (fx > FX_CRACKS - 0.5 && fx < FX_CRACKS + 0.5) {
		// Procedural fracture: thin bright lines near a few seeds. Cheap stand-in
		// for authored crack textures, good enough to judge the look.
		float2 p = uv0 * 6.0;
		float n = Hash(floor(p));
		float d = abs(frac(p.x * 0.7 + n) - 0.5);
		float crack = smoothstep(0.02, 0.0, d) * step(0.82, n);
		c.rgb = lerp(c.rgb, float3(0.75, 0.80, 0.85), crack * 0.55);
	} else if (fx > FX_NIGHTVISION - 0.5 && fx < FX_NIGHTVISION + 0.5) {
		// Luminance to green, with grain and a soft bloom-ish lift.
		float l = dot(c.rgb, float3(0.299, 0.587, 0.114));
		c.rgb = float3(0.15, 1.0, 0.35) * pow(max(l, 0.0), 0.75) * (2.2 + 0.15 * sin(t * 4.0));
		c.rgb += (Hash(uv0 * 1024.0 + t) - 0.5) * 0.06;
	}

	// Premultiplied alpha: rgb is scaled by its own alpha, and the blend is
	// ONE / INV_SRC_ALPHA. The alpha must be RETURNED AS-IS. Forcing it to 1
	// makes INV_SRC_ALPHA zero, which multiplies the destination by zero and
	// blacks out the whole scene - which is exactly what happened.
	//
	// The target has no alpha channel to store, but the blend equation still
	// consumes the shader's output alpha every pixel, so it has to be right.
	// Near-eye artwork keeps its authored/engine lighting and physical tint.
	// Only the dedicated world pass behind this artwork receives NV grading.
	c.rgb *= c.a;
	return c;
}
