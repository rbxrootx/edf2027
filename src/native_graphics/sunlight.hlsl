// Rasterize EDF as usual, then evaluate lighting at visible world positions.
// Input depth is reversed-Z. The shadow rays themselves intersect the scene
// triangle acceleration structures, not a screen-space depth buffer.
#ifdef FULLSCREEN
float4 vertex(uint id : SV_VertexID) : SV_Position {
  return float4(id==2 ? 3.0 : -1.0, id==1 ? 3.0 : -1.0, 0, 1);
}
#else
cbuffer Frame : register(b0) {
  row_major float4x4 fromDepth;
  float4 eye;
  float4 rect;
  float4 sun;
};
RaytracingAccelerationStructure scene : register(t0);
#ifdef MULTISAMPLE
Texture2DMS<float> sceneDepth : register(t1);
float depthAt(int2 p) { return sceneDepth.Load(p,0); }
#else
Texture2D<float> sceneDepth : register(t1);
float depthAt(int2 p) { return sceneDepth.Load(int3(p,0)); }
#endif

float3 unproject(float2 p,float depth) {
  float2 uv=(p-rect.xy)*rect.zw;
  float4 h=mul(float4(uv*float2(2,-2)+float2(-1,1),depth,1),fromDepth);
  return h.xyz/max(1.e-6,h.w);
}
float transmission(float3 origin,float3 direction,float distance) {
  RayDesc ray;
  ray.Origin=origin; ray.Direction=direction;
  ray.TMin=.015; ray.TMax=distance;
  RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH|RAY_FLAG_FORCE_OPAQUE|RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> query;
  query.TraceRayInline(scene,RAY_FLAG_NONE,255,ray);
  while(query.Proceed()) {}
  return query.CommittedStatus()==COMMITTED_TRIANGLE_HIT ? 0.0 : 1.0;
}
float3 slope(float2 p,float2 axis,float depth,float3 rel) {
  // Use the nearer depth neighbour to avoid halos across silhouettes.
  float za=depthAt(int2(p-axis)),zb=depthAt(int2(p+axis));
  return abs(za-depth)<abs(zb-depth) ? rel-unproject(p-axis,za) : unproject(p+axis,zb)-rel;
}
float4 pixel(float4 position : SV_Position) : SV_Target {
  float2 p=position.xy;
  float d=depthAt(int2(p));
  if(d<=0) return 1;
  float3 rel=unproject(p,d);
  float dist=length(rel);
  if(dist>540 || dist<.05) return 1;
  float3 N=cross(slope(p,float2(1,0),d,rel),slope(p,float2(0,1),d,rel));
  if(dot(N,N)<1.e-16) return 1;
  N=normalize(N);
  if(dot(N,rel)>0) N=-N;
  float3 L=normalize(sun.xyz);
  float bias=clamp(.022+dist*.00055,.024,.23);
  float3 origin=eye.xyz+rel+N*bias;
  float3 T=normalize(cross(L,float3(0,0,1)));
  float3 B=cross(L,T);
  float lit=transmission(origin,L,360);
  if(dist<130) {
    // Finite solar disc. Same cone on successive frames, including still cameras.
    lit+=transmission(origin,L+.0045*T,360);
    lit+=transmission(origin,L+.0045*(B*.866-T*.5),360);
    lit+=transmission(origin,L-.0045*(B*.866+T*.5),360);
    lit*=.25;
  }
  float facing=saturate(dot(N,L));
  float ambient=1;
  if(dist<76) {
    T=normalize(cross(N,abs(N.y)<.9?float3(0,1,0):float3(1,0,0)));
    B=cross(N,T);
    float vis=0;
    [unroll] for(int i=0;i<6;i++) {
      float theta=2.39996323*i+.41;
      float r=sqrt((i+.5)/6.);
      float3 ray=(cos(theta)*T+sin(theta)*B)*r+N*sqrt(1-r*r);
      vis+=transmission(origin,ray,2.3);
    }
    ambient=lerp(.64,1.,vis/6.);
    ambient=lerp(ambient,1.,smoothstep(40,76,dist));
  }
  float3 skylight=float3(.62,.695,.805);
  float3 direct=lerp(float3(.96,.98,1.02),float3(1.32,1.22,1.09),sqrt(facing));
  float visibility=lerp(.63,lit,smoothstep(-.13,.18,dot(N,L)));
  float3 lighting=lerp(skylight,direct,visibility)*ambient;
  return float4(lerp(lighting,1.,smoothstep(200,530,dist)),1);
}
#endif
