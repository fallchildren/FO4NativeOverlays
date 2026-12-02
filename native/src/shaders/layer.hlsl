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
#define NATIVE_OVERLAYS_MATERIAL_ABI 3
#define NATIVE_OVERLAYS_MATERIAL_DIAGNOSTICS_ABI 1
#define NATIVE_OVERLAYS_MATERIAL_LIGHTING_ABI 2
#define NATIVE_OVERLAYS_DIRECTIONAL_VISIBILITY_ABI 1
#define NATIVE_OVERLAYS_HEIGHT_SHADOW_ABI 1
#define NATIVE_OVERLAYS_MINIMUM_AMBIENT_ABI 1

struct VSOut
{
	float4 pos : SV_POSITION;
	float2 uv  : TEXCOORD0;
	float2 viewClip : TEXCOORD1; // final camera clip XY, independent of source UV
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
	                   // w = material layout: 0 R, 1 RG, 3 RGBA (environmentMask B / ambient visibility A)
	float4 transform;  // x = roll radians, y = viewport aspect
	float4 scriptParams; // Papyrus params 0..3; RGB is authored in sRGB
	float4 timing;     // x = seconds, y = frame count, z = overlay alpha,
	                   // w = active effect index (see the switch in PSMain)
	float4 surface;    // x = normal map enabled, y = normal strength,
	                   // z = scalar smoothness fallback, w = material map enabled
	float4 breathing;  // film, max opacity, layer eligibility, phase
	float4 keyDirection, fillDirection; // screen-local XYZ, +Y up, +Z viewer
	float4 keyColor, fillColor, interiorAmbient; // per-instance linear RGB
	float4 glass; // glass: enabled/tint/wetness/refraction; material: 0/projection XY/bias X
	float4 scene; // inverse size XY; material ready+encoding (1 linear/2 encoded), projection bias Y
	float4 wet;   // glass: clock/rate/gain/0; material: manual RGB/lighting-contract tag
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
	float4 envAmbientGain;     // ambient scale, diagnostic mode, packed source/flags, exposure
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
	o.viewClip = o.pos.xy;
	o.uv  = c * uvScale + uvOffset;
	return o;
}

Texture2D    layer  : register(t0);
Texture2D    normalMap : register(t1); // glass: Toadstorm droplets data; other layers: normal map
Texture2D    sceneColour : register(t3); // private copy of current pre-HUD composition
TextureCube  steelEnvironment : register(t4); // optional shared linear HDR cube, mean luminance 1
Texture2D    materialMap : register(t2); // glass: rivulets; material: specular strength/smoothness/environment mask/ambient visibility
SamplerState sample : register(s0);

// Textures are authored in sRGB. The engine's HUD target is R11G11B10_FLOAT,
// which is linear: writing sRGB values straight in makes everything read far
// too bright once the frame is tonemapped. Decode to linear when asked.
float3 SrgbToLinear(float3 c)
{
	return (c <= 0.04045) ? (c / 12.92)
	                      : pow(max((c + 0.055) / 1.055, 0.0), 2.4);
}

// Default normal-lit material response. Visibility is separate geometric data,
// never pigment shading, and attenuates INDIRECT illumination only.
float3 MaterialFresnel(float3 f0, float cosine)
{
	return f0 + (1.0 - f0) * pow(1.0 - saturate(cosine), 5.0);
}

float3 MaterialViewDirection(float2 clip)
{
	if (wet.w < 1.5 || glass.y <= 0.0 || glass.z <= 0.0)
		return float3(0.0, 0.0, 1.0);
	// Clip +Y is up. A view ray points into -Z; negate it toward the eye.
	return normalize(float3((float2(glass.w, scene.w) - clip) / glass.yz, 1.0));
}

// Atlas ABI 1 keeps original RGBA material mips in the top rectangle of t2.
// Explicit integer-mip sampling preserves their odd mip dimensions and clamp
// behavior; geometry never bleeds into smoothness/specular/environmentMask/ambient AO.
float4 MaterialAtlasLevel(float2 uv, uint mip, float2 originalSize)
{
	uint width=0,height=0,levels=0; materialMap.GetDimensions(mip,width,height,levels);
	float2 sourceSize=max(uint2(originalSize)>>mip,uint2(1,1));
	float2 at=clamp(uv,0.5/sourceSize,1.0-0.5/sourceSize)*(sourceSize/float2(width,height));
	return materialMap.SampleLevel(sample,at,mip);
}
float4 MaterialDataAt(float2 uv)
{
	if (params.w != 7.0 && params.w != 11.0) return materialMap.Sample(sample,uv);
	uint width=0,height=0,levels=0; materialMap.GetDimensions(0,width,height,levels);
	if (levels==0 || height<2 || (params.w==7.0 && (width<2080 || height<2368))) return float4(surface.z,1.0,0.0,1.0);
	float2 originalSize=float2(width,height*0.5);
	// Isotropic linear sampler, zero mip bias. Compute LOD from original
	// texel-space gradients rather than querying the doubled-height resource.
	float2 dx=ddx(uv)*originalSize,dy=ddy(uv)*originalSize;
	float lod=clamp(0.5*log2(max(max(dot(dx,dx),dot(dy,dy)),1e-20)),0.0,(float)levels-1.0);
	uint low=(uint)floor(lod),high=min(low+1,levels-1);
	return lerp(MaterialAtlasLevel(uv,low,originalSize),MaterialAtlasLevel(uv,high,originalSize),lod-low);
}
float4 MaterialVisibilityTile(float index,float2 position,float2 dimensions)
{
	float2 tile=float2(fmod(index,8.0),floor(index/8.0));
	float2 pixel=tile*float2(260,148)+2.5+clamp(position*float2(256,144)-0.5,0.0,float2(255,143));
	pixel.y+=dimensions.y*0.5;
	return materialMap.SampleLevel(sample,pixel/dimensions,0);
}
// Height atlas v1: deterministic bounded light-ray approximation. RG is a
// linearly decodable UNORM16 height, B is support. No parallax or noise.
float MaterialHeightVisibility(float2 uv,float3 direction)
{
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
	if (((uint)round(max(envAmbientGain.z,0.0)) & 8u)!=0) return 1.0;
#endif
	if(any(uv<0.0)||any(uv>1.0)||!all(isfinite(direction))||dot(direction,direction)<1e-12) return 1.0;
	float2 sourceSize=float2(keyDirection.w,fillDirection.w);
	if(any(sourceSize<=0.0)||keyColor.w<=0.0||fillColor.w<=0.0) return 1.0;
	float sn=sin(transform.x),cs=cos(transform.x);
	direction.xy=float2(cs*direction.x+sn*direction.y,-sn*direction.x+cs*direction.y);
	direction=normalize(direction);
	uint width=0,height=0;materialMap.GetDimensions(width,height);
	if(height<2 || (height&1)!=0) return 1.0;
	float2 size=float2(width,height*.5);
	float2 at=clamp(uv*size,.5,size-.5);
	float4 base=materialMap.SampleLevel(sample,(at+float2(0,size.y))/float2(width,height),0);
	// Keep derivative quads participating even when a receiver is unsupported.
	float h0=(base.r*(65280.0/65535.0)+base.g*(255.0/65535.0))*keyColor.w;
	float visibility=1.0;
	[unroll] for(int j=0;j<8;++j) {
		float t=fillColor.w*((j+1.0)*(j+1.0)/64.0);
		float2 p=uv+direction.xy*float2(1.0,-1.0)/sourceSize*t;
		bool sampleInside=all(p>=0.0)&&all(p<=1.0);
		float2 texel=clamp(p*size,.5,size-.5);
		float4 field=materialMap.SampleLevel(sample,(texel+float2(0,size.y))/float2(width,height),0);
		float h=(field.r*(65280.0/65535.0)+field.g*(255.0/65535.0))*keyColor.w;
		float penetration=h-(h0+direction.z*t)-.0002;
		// Footprint AA plus a slightly softer minimum, centered at the old
		// threshold. Deterministic; no extra texture reads or temporal noise.
		// Evaluate derivatives before the per-sample support/domain branch.
		float halfWidth=clamp(.5*fwidth(penetration),.0003,.001);
		float visible=1.0-smoothstep(.0002-halfWidth,.0002+halfWidth,penetration);
		if(sampleInside && field.b>=.999) visibility=min(visibility,visible);
	}
	return base.b>=.999 ? visibility : 1.0;
}
float MaterialDirectionalVisibility(float2 uv,float3 direction)
{
	if (params.w == 11.0) return MaterialHeightVisibility(uv,direction);
	if (params.w != 7.0) return 1.0;
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
	if (((uint)round(max(envAmbientGain.z,0.0)) & 8u)!=0) return 1.0;
#endif
	float2 beginROI=float2(keyDirection.w,fillDirection.w),endROI=float2(keyColor.w,fillColor.w);
	// Keep complete derivative quads around the ROI, but avoid lookup work on
	// the rest of the full-screen draw. The final mask stays the exact ROI.
	float2 guard=2.0*fwidth(uv);
	bool outside=any(uv<beginROI) || any(uv>endROI);
	if (any(uv<beginROI-guard) || any(uv>endROI+guard) || any(endROI<=beginROI)) return 1.0;
	if (!all(isfinite(direction)) || dot(direction,direction)<1e-12) return 1.0;
	uint width,height;materialMap.GetDimensions(width,height);
	if (width<2080 || height<2368 || (height&1)!=0) return 1.0;
	float sn=sin(transform.x),cs=cos(transform.x);
	direction.xy=float2(cs*direction.x+sn*direction.y,-sn*direction.x+cs*direction.y);
	direction=normalize(direction);
	float azimuth=frac(atan2(direction.y,direction.x)/6.28318530718+1.0)*64.0;
	float low=floor(azimuth),high=fmod(low+1.0,64.0);
	float2 position=(uv-beginROI)/(endROI-beginROI);
	float4 bounds=lerp(MaterialVisibilityTile(low,position,float2(width,height)),
		MaterialVisibilityTile(high,position,float2(width,height)),azimuth-low);
	float theta=acos(clamp(direction.z,-1.0,1.0))/3.14159265359;
	float2 a=bounds.xz,b=bounds.yw;
	float2 footprint=max(max(fwidth(theta-a),fwidth(theta-b)),1e-5);
	float2 start=a<=0.0 ? 1.0 : smoothstep(a-footprint,a+footprint,theta);
	float2 end=b>=1.0 ? 1.0 : 1.0-smoothstep(b-footprint,b+footprint,theta);
	float2 blocked=start*end*saturate((b-a)/(2.0*footprint));
	return outside ? 1.0 : saturate((1.0-blocked.x)*(1.0-blocked.y));
}

float MaterialNativeFamilySpecular(float ndl, float ndv, float ndh, float vdh,
    float smoothness, float strength)
{
    if (ndl <= 0.0 || ndv <= 0.0 || strength <= 0.0) return 0.0;
    float power = exp2(10.0 * saturate(smoothness) + 1.0);
    float distribution = (power + 2.0) * 0.159155 * pow(saturate(ndh), power);
    // Native visibility expressed compactly; finite-denominator guards are
    // overlay safeguards, not evidence that native has identical edge handling.
    float geometryOverView = min(1.0, 2.0 * ndh * min(ndl, ndv) / max(vdh, 1e-4))
        / max(ndv, 1e-4);
    float fresnel = 0.2 + 0.8 * pow(1.0 - saturate(vdh), 5.0);
    // Native cap is BEFORE strength and pi, not a generic specular gain.
    return min(distribution * geometryOverView * fresnel * 0.25, 15.0)
        * strength * 3.141593;
}


// Independent specular strength and smoothness.
float3 MaterialDirectDiffuse(float3 base,float3 n,float3 view,float smoothness,
    float3 light,float3 radiance)
{
    float nl=saturate(dot(n,light)),nv=saturate(dot(n,view));
    if(nl<=0 || nv<=0)return 0.0;
    float r2=(1.0-smoothness)*(1.0-smoothness);
    float a=1.0-0.5*r2/(r2+0.57),b=0.45*r2/(r2+0.09);
    float tangentDot=max(dot(light-n*nl,view-n*nv),0.0);
    float angular=sqrt(saturate((1.0-nl*nl)*(1.0-nv*nv)))/max(max(nl,nv),1e-4);
    return base*(a+b*tangentDot*angular)*nl*radiance;
}
float3 MaterialDirect(float3 base,float3 n,float3 view,float smoothness,float environmentMask,
    float specularWeight,float3 light,float3 radiance)
{
    float nl=saturate(dot(n,light)),nv=saturate(dot(n,view));
    float3 h=light+view;h*=rsqrt(max(dot(h,h),1e-6));
    float s=MaterialNativeFamilySpecular(nl,nv,saturate(dot(n,h)),saturate(dot(view,h)),smoothness,specularWeight);
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
    if(((uint)round(max(envAmbientGain.z,0.0)) & 256u)!=0)s=0.0;
#endif
    // White specular tint; unit strength and smoothness multipliers.
    return MaterialDirectDiffuse(base,n,view,smoothness,light,radiance)+s*nl*radiance;
}

// First fixed-helmet approximation, NOT raytracing an aperture/shell.
// View-space +Z is toward viewer; front of helmet is -Z.
// Front/side untouched. Rear smoothly reduced to50% directly behind.
#ifndef HELMET_OPENING_GATE
#define HELMET_OPENING_GATE 1
#endif
float HelmetOpeningAccess(float3 towardLight)
{
#if HELMET_OPENING_GATE
    return 1.0-0.5*smoothstep(0.0,1.0,towardLight.z);
#else
    return 1.0;
#endif
}

void AccumulateMaterialDirect(float2 geometryUV, float3 base, float3 n, float3 view, float smoothness, float environmentMask,
	float weight, float3 light, float3 radiance, bool splitDiffuse,
	inout float3 total, inout float3 direct, inout float3 diffuse)
{
	radiance *= HelmetOpeningAccess(light);
	if (any(radiance != 0.0)) radiance *= MaterialDirectionalVisibility(geometryUV,light);
	float3 contribution = MaterialDirect(base, n, view, smoothness, environmentMask, weight, light, radiance);
	total += contribution;
	direct += contribution;
	if (splitDiffuse) diffuse += MaterialDirectDiffuse(base, n, view, smoothness, light, radiance);
}
// Source 0 all, 1 engine, 2 authored, 3 sun, 4..7 individual retained locals.
float MaterialDiagnosticSource(uint requested, uint contribution)
{
	return requested == 0 || requested == contribution ||
		(requested == 1 && contribution != 2) ? 1.0 : 0.0;
}

float3 EngineAmbientAt(float3 viewDirection)
{
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
	if (envControl.x > 0.5) {
		float3 worldDirection = viewDirection.x * envViewToWorld[0].xyz
			+ viewDirection.y * envViewToWorld[1].xyz + viewDirection.z * envViewToWorld[2].xyz;
		float3 ambient;
		[unroll] for (int ch = 0; ch < 3; ++ch)
			ambient[ch] = pow(max(0.0, dot(envAmbient[ch].xyz, worldDirection) + envAmbient[ch].w), 2.2);
		return ambient * envAmbientGain.x;
	}
#endif
	return float3(0.0, 0.0, 0.0);
}


// Native003185 ambient specular factor. AO remains a separate overlay visibility.
float3 Fo4AmbientSpecular(float3 n,float3 view,float g,float s,float ao,float3 radiance)
{
    return max(radiance,0.0)*s*0.25*pow(1.0-saturate(dot(n,view)),3.0-g)*ao;
}
float3 Fo4Environment(float3 n,float3 view,float g,float s,float mask,float ao,float3 illumination,uint mode)
{
    if(dot(n,view)<=0.0)return 0.0;
    uint w,h,levels;steelEnvironment.GetDimensions(0,w,h,levels);
    if(w==0 || levels==0)return 0.0;
    float3 r=reflect(-view,n),world=r;
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
    if(envControl.x>0.5)world=r.x*envViewToWorld[0].xyz+r.y*envViewToWorld[1].xyz+r.z*envViewToWorld[2].xyz;
#endif
    // Native composite mip uses6*(1-g)+depth/512. Overlay has no native view depth;
    // use zero depth and clamp to the actual authored cube's available levels.
    float3 cube=steelEnvironment.SampleLevel(sample,normalize(world),min(6.0*(1.0-g),(float)(levels-1))).rgb;
    float response=3.0*s*sqrt(saturate(g-0.3))*mask;
    if(mode==10)return cube;
    if(mode==11)return max(illumination,0.0);
    if(mode==12)return response.xxx;
    if(mode==13)return ao.xxx;
    // Explicit overlay bridge: captured ambient illuminates authored environment.
    // This is NOT a reconstruction of native composite's upstream A/L/q inputs.
    return cube*max(illumination,0.0)*response*ao;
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
	// Most interior pixels are the transparent viewing aperture. Avoid shading
	// empty pixels; this does not alter coverage, optics, or unlit effects.
	if (surface.x > 0.5 && c.a <= 0.0) return float4(0.0, 0.0, 0.0, 0.0);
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
		float4 materialData = surface.w > 0.5 ? MaterialDataAt(uv) : float4(1.0, 0.0, 0.0, 1.0);
		float smoothness = saturate(materialData.g);
		float specularWeight = surface.w > 0.5 && params.w > 0.5 ? saturate(materialData.r) : 1.0;
		bool rgbaMaterial = surface.w > 0.5 && params.w > 2.5;
		float environmentMask = rgbaMaterial ? saturate(materialData.b) : 0.0;
		float ambientVisibility = rgbaMaterial ? saturate(materialData.a) : 1.0;
		uint debugMode = 0, debugSource = 0, debugFlags = 0;
		float debugExposure = 1.0;
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
		debugMode = (uint)envAmbientGain.y;
		uint debugPacked = (uint)envAmbientGain.z;
		debugFlags = debugPacked & 143; // low four flags plus scene-only bypass bit 7
		debugSource = (debugPacked >> 4) & 7;
		debugExposure = envAmbientGain.w > 0.0 ? envAmbientGain.w : 1.0;
#endif
		if (debugFlags & 1) n = float3(0.0, 0.0, 1.0);
		if (debugFlags & 4) ambientVisibility = 1.0;
		// Raw data views are deliberately visible in darkness. They are display
		// colours, NOT lit radiance; exposure controls only the lighting views.
		if (debugMode >= 1 && debugMode <= 5) {
			float3 display = n * 0.5 + 0.5;
			if (debugMode == 2) display = smoothness.xxx;
			if (debugMode == 3) display = specularWeight.xxx;
			if (debugMode == 4) display = environmentMask.xxx;
			if (debugMode == 5) display = ambientVisibility.xxx;
			return float4((params.x > 0.5 ? SrgbToLinear(display) : display) * c.a, c.a);
		}
		float3 base = params.x > 0.5 ? saturate(c.rgb) : SrgbToLinear(saturate(c.rgb));
		if (debugFlags & 2) base = float3(0.18, 0.18, 0.18);
		float authored = MaterialDiagnosticSource(debugSource, 2);
		bool engineReady = false;
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
		engineReady = envControl.x > 0.5;
#endif
		// Definition ambient is a fallback, not a second world illumination.
		// Explicit script ambient remains an independent local rig. Diagnostic isolation
		// can still show either raw source independently of the default policy.
		bool authoredAmbient = !engineReady || interiorAmbient.w > 0.5;
		if (debugSource == 2) authoredAmbient = true;
		if (debugSource == 1) authoredAmbient = false;
		float useAuthoredAmbient = authoredAmbient ? authored : 0.0;
		float useEngineAmbient = engineReady && (debugSource == 0 || debugSource == 1) ? 1.0 : 0.0;
		float3 manualGain = wet.w > 0.5 ? wet.rgb : tint.rgb;
		float3 ambient = interiorAmbient.rgb * useAuthoredAmbient * tint.rgb
			+ EngineAmbientAt(n) * useEngineAmbient * manualGain;
		float3 indirectDiffuse = base * ambient * ambientVisibility;
		float3 linearColour = indirectDiffuse;
		float3 view = MaterialViewDirection(i.viewClip);
		float3 reflected = reflect(-view, n);
		float3 reflectionDiagnostic=0.0;
        float3 ambientReflection=interiorAmbient.rgb*useAuthoredAmbient*tint.rgb
            +EngineAmbientAt(reflected)*useEngineAmbient*manualGain;
        float3 indirectSpecular=Fo4AmbientSpecular(n,view,smoothness,specularWeight,ambientVisibility,ambientReflection);
        float3 environment=Fo4Environment(n,view,smoothness,specularWeight,environmentMask,ambientVisibility,ambientReflection,debugMode);
        reflectionDiagnostic=environment;
        indirectSpecular+=environment;
		linearColour += indirectSpecular;
		float3 direct = float3(0.0, 0.0, 0.0), directDiffuse = float3(0.0, 0.0, 0.0);
		bool splitDiffuse = debugMode == 8 || debugMode == 9;
		AccumulateMaterialDirect(uv, base, n, view, smoothness, environmentMask, specularWeight,
			normalize(keyDirection.xyz), keyColor.rgb * authored, splitDiffuse, linearColour, direct, directDiffuse);
		AccumulateMaterialDirect(uv, base, n, view, smoothness, environmentMask, specularWeight,
			normalize(fillDirection.xyz), fillColor.rgb * authored, splitDiffuse, linearColour, direct, directDiffuse);
#if !defined(NATIVE_OVERLAYS_MATERIAL_ONLY)
		if (envControl.x > 0.5) {
			if (envControl.z > 0.5)
				AccumulateMaterialDirect(uv, base, n, view, smoothness, environmentMask, specularWeight,
					normalize(envSunDirection.xyz), envSunColor.rgb * MaterialDiagnosticSource(debugSource, 3),
					splitDiffuse, linearColour, direct, directDiffuse);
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
				AccumulateMaterialDirect(uv, base, n, view, smoothness, environmentMask,
					specularWeight * saturate(envLightColor[li].w), offset / max(distance, 1e-4),
					envLightColor[li].rgb * attenuation * MaterialDiagnosticSource(debugSource, li + 4),
					splitDiffuse, linearColour, direct, directDiffuse);
			}
		}
#endif

        // Artistic dark readability: diffuse + faint ambient sheen, no cube boost.
        // Unit tests that assert physical illumination compile with
        // NATIVE_OVERLAYS_NO_ARTISTIC_FILL; production never defines it.
        // No hard output floor, no fabricated directional lamp. AO remains effective.
        // Real shaded illumination (including direct specular) suppresses both terms.
#if !defined(NATIVE_OVERLAYS_NO_ARTISTIC_FILL)
        if(debugMode==0 && debugSource==0) {
            float illumination=max(dot(max(ambient,0.0),float3(0.2126,0.7152,0.0722)),
                dot(max(linearColour,0.0),float3(0.2126,0.7152,0.0722)));
            float darkWeight=1.0-smoothstep(0.002,0.02,illumination);
            float3 softDiffuse=base*0.006*ambientVisibility;
            // Artistic weak environment illumination, actual authored cube pattern.
            // Spec strength/smoothness/environment mask/AO all retain their role.
            float3 softSheen=Fo4Environment(n,view,smoothness,specularWeight,
                environmentMask,ambientVisibility,float3(0.008,0.008,0.008),0);
            linearColour+=(softDiffuse+softSheen)*darkWeight;
        }
#endif
		if (debugMode == 6) linearColour = indirectDiffuse + indirectSpecular;
		if (debugMode == 7) linearColour = direct;
		if (debugMode == 8) linearColour = indirectSpecular + direct - directDiffuse;
		if (debugMode == 9) linearColour = indirectDiffuse + directDiffuse;
		// Environment component views: steel only, no direct/diffuse contamination.
		if (debugMode>=10 && debugMode<=14) linearColour=reflectionDiagnostic;
		linearColour *= debugExposure;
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
