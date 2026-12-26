// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from heurazy's mario-kart-wii-VR-port (GPL-3.0-or-later).
//
// VR cockpit overlay: the tracked hands and the sports' guide lines, drawn per
// eye in metres against the replayed scene's depth.
#pragma once
#include "common.hpp"
#include "stereo_multiview.hpp"
#include "../webgpu/gpu.hpp"
#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace aurora::gfx::cockpit {
using V = std::array<float, 3>;
using M = std::array<float, 12>;
inline V add(V a, V b) { return {a[0]+b[0], a[1]+b[1], a[2]+b[2]}; }
inline V sub(V a, V b) { return {a[0]-b[0], a[1]-b[1], a[2]-b[2]}; }
inline V mul(V a, float b) { return {a[0]*b, a[1]*b, a[2]*b}; }
inline float dot(V a, V b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline V cross(V a, V b) { return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]}; }
inline V norm(V a) { return mul(a, 1/std::sqrt(std::max(dot(a,a), 1e-10f))); }
inline V point(const float* m, V p) {
  return {m[0]*p[0]+m[1]*p[1]+m[2]*p[2]+m[3], m[4]*p[0]+m[5]*p[1]+m[6]*p[2]+m[7],
          m[8]*p[0]+m[9]*p[1]+m[10]*p[2]+m[11]};
}
inline M identity() { return {1,0,0,0,0,1,0,0,0,0,1,0}; }
inline M compose(const M& a, const M& b) {
  M result{};
  for(int r=0;r<3;++r) {
    for(int c=0;c<3;++c) for(int k=0;k<3;++k) result[r*4+c]+=a[r*4+k]*b[k*4+c];
    result[r*4+3]=a[r*4+3];
    for(int k=0;k<3;++k) result[r*4+3]+=a[r*4+k]*b[k*4+3];
  }
  return result;
}
inline M inverse(const M& m) {
  M out=identity();
  for(int r=0;r<3;++r) for(int c=0;c<3;++c) out[r*4+c]=m[c*4+r];
  const auto p=point(out.data(), {-m[3],-m[7],-m[11]});
  out[3]=p[0];out[7]=p[1];out[11]=p[2];return out;
}
inline M from_pose(const float* p) {
  const float x=p[0],y=p[1],z=p[2],w=p[3];
  return {1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),p[4],
          2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),p[5],
          2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),p[6]};
}
struct HandMesh {
  std::vector<AuroraVRHandVertex> vertices;
  std::vector<uint16_t> indices;
  std::array<M,26> bind{}, inverseBind{};
  std::array<int32_t,26> parents{};
};
inline std::mutex meshMutex;
inline std::array<std::shared_ptr<const HandMesh>,2> meshes;
struct Vertex { V position, color; };
inline void triangle(std::vector<Vertex>& vertices, V a, V b, V c, V color) {
  const V normal=norm(cross(sub(b,a),sub(c,a)));
  const float light=0.55f+0.45f*std::abs(dot(normal,norm({0.3f,0.8f,0.5f})));
  color=mul(color,light);
  vertices.insert(vertices.end(),{{a,color},{b,color},{c,color}});
}
inline void tube(std::vector<Vertex>& v, V a, V b, float radius, V color, int sides=8) {
  const auto direction=norm(sub(b,a));
  const auto u=norm(cross(direction,std::abs(direction[1])<0.9f?V{0,1,0}:V{1,0,0}));
  const auto w=cross(direction,u);
  for(int i=0;i<sides;++i) {
    const float t=float(i)*6.2831853f/sides, t1=float(i+1)*6.2831853f/sides;
    const V o=mul(add(mul(u,std::cos(t)),mul(w,std::sin(t))),radius);
    const V p=mul(add(mul(u,std::cos(t1)),mul(w,std::sin(t1))),radius);
    triangle(v,add(a,o),add(b,o),add(b,p),color);
    triangle(v,add(a,o),add(b,p),add(a,p),color);
    triangle(v,a,add(a,p),add(a,o),color);
    triangle(v,b,add(b,o),add(b,p),color);
  }
}
inline void smooth_tube(std::vector<Vertex>& v, V a, V b, float radius, V color, int sides=24) {
  const auto direction=norm(sub(b,a));
  const auto u=norm(cross(direction,std::abs(direction[1])<0.9f?V{0,1,0}:V{1,0,0}));
  const auto w=cross(direction,u);
  const V lightDir=norm({0.3f,0.8f,0.5f});
  const auto shade=[&](V n) { return mul(color,0.55f+0.45f*std::abs(dot(n,lightDir))); };
  for(int i=0;i<sides;++i) {
    const float t=float(i)*6.2831853f/sides, t1=float(i+1)*6.2831853f/sides;
    const V n0=add(mul(u,std::cos(t)),mul(w,std::sin(t)));
    const V n1=add(mul(u,std::cos(t1)),mul(w,std::sin(t1)));
    const V o=mul(n0,radius), p=mul(n1,radius);
    const V c0=shade(n0), c1=shade(n1);
    v.insert(v.end(),{{add(a,o),c0},{add(b,o),c0},{add(b,p),c1}});
    v.insert(v.end(),{{add(a,o),c0},{add(b,p),c1},{add(a,p),c1}});
    triangle(v,a,add(a,p),add(a,o),color);
    triangle(v,b,add(b,o),add(b,p),color);
  }
}
// A see-through beam that reads as round (user, 2026-12-21: "semi transparent and look properly
// cylindrical"): only the half facing the viewer is emitted (no doubled back faces under alpha blending,
// no end caps), shaded by how squarely each side faces the viewer: dim rims, a bright core and a thin
// highlight down the middle.
inline void beam_tube(std::vector<Vertex>& v, V a, V b, float radius, V color, V viewer, int sides=32) {
  const auto direction=norm(sub(b,a));
  const auto u=norm(cross(direction,std::abs(direction[1])<0.9f?V{0,1,0}:V{1,0,0}));
  const auto w=cross(direction,u);
  const auto toViewer=[&](V p) { const V d=sub(viewer,p); return norm(sub(d,mul(direction,dot(d,direction)))); };
  const V va=toViewer(a), vb=toViewer(b);
  const auto shade=[&](float facing) {
    const float f=std::clamp(facing,0.0f,1.0f);
    const float core=0.30f+0.70f*f, glint=0.55f*std::pow(f,12.0f);
    return V{std::min(1.0f,color[0]*core+glint),std::min(1.0f,color[1]*core+glint),std::min(1.0f,color[2]*core+glint)};
  };
  for(int i=0;i<sides;++i) {
    const float t=float(i)*6.2831853f/sides, t1=float(i+1)*6.2831853f/sides;
    const V n0=add(mul(u,std::cos(t)),mul(w,std::sin(t)));
    const V n1=add(mul(u,std::cos(t1)),mul(w,std::sin(t1)));
    const float fa0=dot(n0,va), fa1=dot(n1,va), fb0=dot(n0,vb), fb1=dot(n1,vb);
    if(std::max({fa0,fa1,fb0,fb1})<=0.0f) continue;  // back half
    const V o=mul(n0,radius), p=mul(n1,radius);
    v.insert(v.end(),{{add(a,o),shade(fa0)},{add(b,o),shade(fb0)},{add(b,p),shade(fb1)}});
    v.insert(v.end(),{{add(a,o),shade(fa0)},{add(b,p),shade(fb1)},{add(a,p),shade(fa1)}});
  }
}
inline void ellipsoid(std::vector<Vertex>& vertices,V center,V radii,V color,int rings=6,int segments=12) {
  const auto surface=[&](int ring,int segment) {
    const float latitude=float(ring)*3.14159265f/rings,longitude=float(segment)*6.2831853f/segments;
    return add(center,{radii[0]*std::sin(latitude)*std::cos(longitude),radii[1]*std::cos(latitude),
        radii[2]*std::sin(latitude)*std::sin(longitude)});
  };
  for(int ring=0;ring<rings;++ring) for(int segment=0;segment<segments;++segment) {
    const auto a=surface(ring,segment),b=surface(ring+1,segment),c=surface(ring+1,segment+1),d=surface(ring,segment+1);
    if(ring>0) triangle(vertices,a,b,d,color);
    if(ring<rings-1) triangle(vertices,b,c,d,color);
  }
}
// Mii hands (ViiSports, user 2026-12-15: "Miis do not have fingers"): a Mii's hand is a plain ball, so
// each tracked hand is drawn as one smooth sphere centred on the palm (the grip origin, or the palm
// joint when hand tracking drives it), sized like a real fist, whatever the hand is doing.
// Smooth-shaded (user, run base_1797393586: "need some kind of smoothing or more polygons"): each vertex
// is lit from the sphere's own normal with wrap lighting (0.5 on the dark side to 1.0 facing the light),
// over 16 x 32 facets, instead of triangle()'s one flat light per facet.
inline constexpr bool kMiiHands=true;
inline constexpr float kMiiHandRadius=0.042f;
inline void smooth_sphere(std::vector<Vertex>& v,V center,float radius,V color,int rings=16,int segments=32) {
  const V light=norm({0.3f,0.8f,0.5f});
  const auto vertex=[&](int ring,int segment) {
    const float latitude=float(ring)*3.14159265f/rings,longitude=float(segment)*6.2831853f/segments;
    const V n{std::sin(latitude)*std::cos(longitude),std::cos(latitude),std::sin(latitude)*std::sin(longitude)};
    const float lit=0.5f+0.5f*(0.5f+0.5f*dot(n,light));
    return Vertex{add(center,mul(n,radius)),mul(color,lit)};
  };
  for(int ring=0;ring<rings;++ring) for(int segment=0;segment<segments;++segment) {
    const Vertex a=vertex(ring,segment),b=vertex(ring+1,segment),c=vertex(ring+1,segment+1),d=vertex(ring,segment+1);
    if(ring>0) v.insert(v.end(),{a,b,d});
    if(ring<rings-1) v.insert(v.end(),{b,c,d});
  }
}
inline void mii_hand(std::vector<Vertex>& v, const AuroraCockpitHand& hand, bool joints) {
  // Tan skin (user, run base_1797475676: "should be tan, not pure white"); was {0.91, 0.95, 1.0}.
  const V skin{0.93f,0.74f,0.56f};
  const float* m=joints?hand.seatFromJoint[0]:hand.seatFromGrip;
  smooth_sphere(v,{m[3],m[7],m[11]},kMiiHandRadius,skin);
}
// Rounded palm and individually articulated fingers, in the controller's grip
// space as OpenXR defines it: the origin is the palm centroid, -Z runs up the
// tube the curled fingers form (little finger towards thumb), and +X is normal
// to the palm - *away* from it on the left hand, *into* it on the right. That
// asymmetry is what makes both grips carry the same orientation when the hands
// hold a wheel symmetrically, so the fingers run along -Y on both, and it is
// the geometry across the palm that mirrors: fingers close towards +X on the
// left hand and -X on the right, with the thumb on the same side. Building the
// fingers on any other axis bends them out of the back of the hand (seen on a
// Quest 3 on 2026-09-22) or, for the right hand alone, points them at the
// player (seen on the PC on 2026-09-23).
inline void glove(std::vector<Vertex>& v, const AuroraCockpitHand& hand, int side) {
  const size_t start=v.size();
  const V white{0.91f,0.95f,1.0f};
  const float palm=side==0?1.0f:-1.0f; // hand 0 is the left one
  const float curl=std::clamp(hand.squeeze,0.0f,1.0f);
  // Thin through the palm's normal, a little wider across the knuckles than
  // the palm is long.
  ellipsoid(v,{0,0,0},{0.018f,0.043f,0.041f},white);
  for(int finger=0;finger<4;++finger) {
    // Index finger nearest the thumb (-Z), little finger last.
    V a{0.0f,-0.030f,-0.025f+finger*0.017f};
    const float length=finger==0||finger==3?0.021f:0.026f;
    for(int joint=0;joint<3;++joint) {
      const float angle=curl*(0.55f+joint*0.8f);
      V b=add(a,{palm*std::sin(angle)*length,-std::cos(angle)*length,0.0f});
      tube(v,a,b,0.008f,white);
      ellipsoid(v,b,{0.008f,0.008f,0.008f},white);a=b;
    }
  }
  // Thumb: out of the palm's thumb side, closing across the fingers.
  const V thumbKnuckle{palm*0.026f,-0.034f,-0.030f};
  tube(v,{palm*0.010f,-0.012f,-0.034f},thumbKnuckle,0.010f,white);
  tube(v,thumbKnuckle,{palm*(0.030f+0.014f*curl),-(0.052f-0.016f*curl),-0.020f},0.009f,white);
  for(size_t i=start;i<v.size();++i) v[i].position=point(hand.seatFromGrip,v[i].position);
}
// Blends the runtime mesh with one skinning matrix per joint (joints left out
// by `valid` do not pull), then places it: shifted by `offset` and carried by
// `seatFromMesh` when there is one.
inline void skin_mesh(std::vector<Vertex>& out, const HandMesh& mesh, const std::array<M,26>& skin,
                      const std::array<bool,26>& valid, V offset, const float* seatFromMesh) {
  std::vector<V> points(mesh.vertices.size());
  for(size_t i=0;i<points.size();++i) {
    const auto& v=mesh.vertices[i]; V p{}; float total=0;
    for(int w=0;w<4;++w) if(v.joints[w]>=0&&v.joints[w]<26&&valid[v.joints[w]]&&v.weights[w]>0) {
      p=add(p,mul(point(skin[v.joints[w]].data(),{v.position[0],v.position[1],v.position[2]}),v.weights[w]));
      total+=v.weights[w];
    }
    if(total>0) p=mul(p,1/total);
    p=add(p,offset);
    points[i]=seatFromMesh?point(seatFromMesh,p):p;
  }
  for(size_t i=0;i+2<mesh.indices.size();i+=3)
    triangle(out,points[mesh.indices[i]],points[mesh.indices[i+1]],points[mesh.indices[i+2]],{0.91f,0.95f,1.0f});
}
inline void runtime_hand(std::vector<Vertex>& out, const AuroraCockpitHand& hand, const HandMesh& mesh) {
  std::array<M,26> posed{}, skin{};
  std::array<bool,26> done{};
  const float curl=std::clamp(hand.squeeze,0.0f,1.0f);
  // Bind hierarchy is supplied by the runtime. Root and wrist stay rigid;
  // finger joints curl locally when controllers provide squeeze input.
  for(int pass=0;pass<26;++pass) for(int j=0;j<26;++j) {
    if(done[j]) continue;
    const int parent=mesh.parents[j];
    if(parent>=0&&parent<26&&!done[parent]) continue;
    M local=parent>=0&&parent<26?compose(mesh.inverseBind[parent],mesh.bind[j]):mesh.bind[j];
    const bool fingerJoint=j>=2 && j!=6 && j!=11 && j!=16 && j!=21;
    if(fingerJoint) {
      // OpenXR joints point -Z toward the fingertip and +Y out of the back
      // of the hand. Flexion is therefore negative about local X, for both
      // hands; positive angles bend the fingers backward on runtime meshes.
      const float a=-curl*(j<6?0.3f:0.75f),c=std::cos(a),s=std::sin(a);
      local=compose(local,M{1,0,0,0,0,c,-s,0,0,s,c,0});
    }
    posed[j]=parent>=0&&parent<26?compose(posed[parent],local):local;
    skin[j]=compose(mesh.inverseBind[1],compose(posed[j],mesh.inverseBind[j]));
    done[j]=true;
  }
  // The wrist sits behind the controller grip/palm origin.
  skin_mesh(out,mesh,skin,done,{0,0,0.04f},hand.seatFromGrip);
}
// The hand-tracking joints are all finite: the hand is drawn from them.
inline bool joints_finite(const AuroraCockpitHand& hand) {
  const auto finite=[](float value) {
    uint32_t bits; std::memcpy(&bits,&value,sizeof(bits)); return (bits&0x7f800000u)!=0x7f800000u;
  };
  for(int j=0;j<AURORA_VR_HAND_JOINT_COUNT;++j) {
    if(!finite(hand.jointRadii[j])) return false;
    for(float value : hand.seatFromJoint[j]) if(!finite(value)) return false;
  }
  return true;
}
inline M joint_matrix(const AuroraCockpitHand& hand, int joint) {
  M m; std::memcpy(m.data(),hand.seatFromJoint[joint],sizeof(m)); return m;
}
// The runtime mesh posed by the tracked joints themselves: the bind poses are
// in the mesh's own space, as xrLocateHandJointsEXT reports poses, so each
// joint's skinning matrix is its tracked pose times its inverse bind pose,
// already in the seated frame. Nothing curls and the grip plays no part.
inline void tracked_hand(std::vector<Vertex>& out, const AuroraCockpitHand& hand, const HandMesh& mesh) {
  std::array<M,26> skin{};
  std::array<bool,26> valid{};
  for(int j=0;j<26;++j) { skin[j]=compose(joint_matrix(hand,j),mesh.inverseBind[j]); valid[j]=true; }
  skin_mesh(out,mesh,skin,valid,{0,0,0},nullptr);
}
// Without a runtime mesh (PC runtimes report joints but no XR_FB mesh), the
// tracked joints as a skeleton: each finger a chain of tubes from the wrist to
// its tip, the joints' own radii, and a ball in the palm.
inline void joint_skeleton(std::vector<Vertex>& v, const AuroraCockpitHand& hand) {
  const V white{0.91f,0.95f,1.0f};
  const auto at=[&](int joint) -> V {
    return {hand.seatFromJoint[joint][3],hand.seatFromJoint[joint][7],hand.seatFromJoint[joint][11]};
  };
  const auto radius=[&](int joint) { return std::clamp(hand.jointRadii[joint],0.004f,0.02f); };
  constexpr int metacarpal[5]{2,6,11,16,21}, tip[5]{5,10,15,20,25};
  for(int finger=0;finger<5;++finger) {
    tube(v,at(1),at(metacarpal[finger]),radius(metacarpal[finger]),white);
    for(int joint=metacarpal[finger];joint<tip[finger];++joint) {
      tube(v,at(joint),at(joint+1),radius(joint+1),white);
      ellipsoid(v,at(joint+1),{radius(joint+1),radius(joint+1),radius(joint+1)},white);
    }
  }
  const float palm=std::clamp(hand.jointRadii[0],0.015f,0.03f);
  ellipsoid(v,at(0),{palm,palm,palm},white);
}
// Guide segments (aurora_set_stereo_guide_segments / aurora_set_stereo_guide_ribbons): flat ribbons in
// the seated frame, lying in the plane of the seat's horizontal (normal +Y), e.g. a golf aim line or
// power meter on the ground. Each channel is published on its own, with a colour per segment, and
// lapses 200 ms after its last call, so a producer that stops publishing leaves nothing behind.
// A channel published with kGuideTube is drawn as thin tubes instead (visible from any side, e.g. a
// ball trail in the air) whose radius is halfWidth radians times the segment's distance from the seat
// origin (at least 4 mm), so a far segment keeps the same apparent thickness as a near one.
inline constexpr uint32_t kMaxGuideSegments=96;
inline constexpr uint32_t kGuideChannels=8;
inline constexpr uint32_t kGuideTube=1;
// kGuideLift: every point is moved kGuideLiftMeters toward the viewer (the midpoint of the eyes) along
// its line of sight. Its place on screen stays the same, but uneven ground up to that much above the
// flat ribbon no longer cuts into it: a flat marking reads as painted onto the ground from the eye.
inline constexpr uint32_t kGuideLift=2;
inline constexpr float kGuideLiftMeters=0.05f;
// kGuideOnTop: drawn after everything else in the overlay at the nearest depth, so no scene draw (the far
// plane, a sky dome, terrain or a later draw in the same pass) can hide any part of it (a golf ball trail
// that reaches hundreds of metres away).
inline constexpr uint32_t kGuideOnTop=4;
// kGuideTranslucent: alpha-blended guide (no depth write, no stencil write; constant radius when kGuideTube).
inline constexpr uint32_t kGuideTranslucent=8;
// kGuideQuad (ViiSports Bowling hall walls, 2026-12-22): each segment's two points are opposite corners of a
// solid quad instead of a ribbon. Corners at different heights make a vertical quad standing on the line
// between them (any direction); corners at the same height make a horizontal quad whose edges run along the
// seat's X and Z axes. halfWidth is unused. Both faces are drawn.
inline constexpr uint32_t kGuideQuad=16;
// kGuideWood (with kGuideQuad, ViiSports Bowling walls): the quad is unlit and shaded by the opaque fragment shader
// with a procedural striped wood pattern like the hall's ceiling. Its colour carries the quad's own metres
// (along, up, -1) instead of a colour; the segment colours are ignored.
inline constexpr uint32_t kGuideWood=32;
// kGuideSmooth (with kGuideTube, ViiSports golf ball tracer): the segments form one line (each starts where the one
// before ends) and are drawn as a single smooth tube, see smooth_line.
inline constexpr uint32_t kGuideSmooth=64;
struct Guide {
  std::array<float,kMaxGuideSegments*6> points{};
  std::array<V,kMaxGuideSegments> colors{};
  uint32_t count=0;
  float halfWidth=0;
  uint32_t flags=0;
  std::chrono::steady_clock::time_point at{};
};
inline std::mutex guideMutex;
inline std::array<Guide,kGuideChannels> guides;
inline std::atomic<uint64_t> guideRevision{1};
inline bool guide_fresh(const Guide& g) {
  return g.count>0 && std::chrono::steady_clock::now()-g.at<std::chrono::milliseconds(200);
}
// The cache key for the frame's geometry: changes when a guide changes or lapses.
inline uint64_t guide_key() {
  std::lock_guard lock(guideMutex);
  uint64_t freshMask=0;
  for(uint32_t c=0;c<kGuideChannels;++c) if(guide_fresh(guides[c])) freshMask|=1ull<<c;
  return freshMask?(guideRevision.load()<<kGuideChannels)|freshMask:0;
}
// colors: count RGB triples, or (uniform) a single triple when uniformColor is set.
inline void set_guide(uint32_t channel,const float* points,uint32_t count,float halfWidth,const float* colors,
                      bool uniformColor,uint32_t flags=0) {
  if(channel>=kGuideChannels) return;
  std::lock_guard lock(guideMutex);
  Guide& guide=guides[channel];
  const uint32_t n=(points!=nullptr&&colors!=nullptr)?std::min(count,kMaxGuideSegments):0;
  bool changed=n!=guide.count||halfWidth!=guide.halfWidth||flags!=guide.flags;
  guide.flags=flags;
  for(uint32_t i=0;i<n*6;++i) { changed|=guide.points[i]!=points[i]; guide.points[i]=points[i]; }
  for(uint32_t i=0;i<n;++i) {
    const float* c=uniformColor?colors:colors+i*3;
    const V col{c[0],c[1],c[2]};
    changed|=col!=guide.colors[i]; guide.colors[i]=col;
  }
  guide.count=n;guide.halfWidth=halfWidth;guide.at=std::chrono::steady_clock::now();
  if(changed) guideRevision.fetch_add(1);
}
// One continuous tube through a guide's points (user, 2026-12-22, golf tracer: "You can see where each segment starts
// and ends"): a Catmull-Rom curve with shared rings, so thickness, colour and shading run on across the points.
// Sharp corners (a bounce) stay corners. The colour at a point is the mean of its two segments.
inline void smooth_line(std::vector<Vertex>& v, const Guide& g, V viewer) {
  constexpr int kSub=3,kSides=10;
  struct Point { V p,c; };
  std::array<Point,kMaxGuideSegments+1> pts;
  uint32_t n=0;
  const auto at=[&](uint32_t k) { return V{g.points[k*3],g.points[k*3+1],g.points[k*3+2]}; };
  for(uint32_t i=0;i<=g.count;++i) {
    const V p=i<g.count?at(i*2):at(i*2-1);
    const V c=mul(add(g.colors[i>0?i-1:0],g.colors[i<g.count?i:g.count-1]),0.5f);
    if(n>0) { const V d=sub(p,pts[n-1].p); if(dot(d,d)<1e-6f) continue; }
    pts[n++]={p,c};
  }
  if(n<2) return;
  // Every part has the same depth (kGuideOnTop), so the last drawn wins: draw the far end first.
  { const V a=sub(pts[0].p,viewer),b=sub(pts[n-1].p,viewer); if(dot(a,a)<dot(b,b)) std::reverse(pts.begin(),pts.begin()+n); }
  // Tangent at a point for the segment on one side of it.
  const auto tangent=[&](uint32_t i,uint32_t seg) {
    const V own=sub(pts[seg+1].p,pts[seg].p);
    if(i==0||i==n-1) return own;
    const V in=sub(pts[i].p,pts[i-1].p),out=sub(pts[i+1].p,pts[i].p);
    if(dot(norm(in),norm(out))<0.8f) return own;
    const float len=std::sqrt(dot(own,own));
    return mul(norm(add(norm(in),norm(out))),len);
  };
  struct Ring { V p,c; std::array<V,kSides> offset; std::array<float,kSides> facing; };
  Ring prev{};
  V u{0,0,0};
  bool have=false;
  const auto ring=[&](V p,V c,V dir) {
    Ring r{};r.p=p;
    // The side vector is carried along the line, so the tube does not twist.
    V side=have?sub(u,mul(dir,dot(u,dir))):V{0,0,0};
    if(dot(side,side)<1e-4f) side=cross(dir,std::abs(dir[1])<0.9f?V{0,1,0}:V{1,0,0});
    u=norm(side);have=true;
    const V w=cross(dir,u),toEye=sub(viewer,p);
    const V face=norm(sub(toEye,mul(dir,dot(toEye,dir))));
    const float radius=std::max(0.004f,std::clamp(g.halfWidth,0.0f,0.02f)*std::sqrt(dot(toEye,toEye)));
    r.c=c;
    for(int k=0;k<kSides;++k) {
      const float t=float(k)*6.2831853f/kSides;
      const V normal=add(mul(u,std::cos(t)),mul(w,std::sin(t)));
      r.offset[k]=mul(normal,radius);r.facing[k]=dot(normal,face);
    }
    return r;
  };
  const auto shade=[](const Ring& r,int k) { return mul(r.c,0.78f+0.22f*std::clamp(r.facing[k],0.0f,1.0f)); };
  const auto cap=[&](const Ring& r) {
    for(int k=0;k<kSides;++k) {
      const V c=mul(r.c,0.9f);
      v.insert(v.end(),{{r.p,c},{add(r.p,r.offset[k]),c},{add(r.p,r.offset[(k+1)%kSides]),c}});
    }
  };
  for(uint32_t s=0;s+1<n;++s) {
    const V a=pts[s].p,b=pts[s+1].p,ta=tangent(s,s),tb=tangent(s+1,s);
    for(int j=(s==0?0:1);j<=kSub;++j) {
      const float t=float(j)/kSub,t2=t*t,t3=t2*t;
      const V p=add(add(mul(a,2*t3-3*t2+1),mul(ta,t3-2*t2+t)),add(mul(b,3*t2-2*t3),mul(tb,t3-t2)));
      const V d=add(add(mul(a,6*t2-6*t),mul(ta,3*t2-4*t+1)),add(mul(b,6*t-6*t2),mul(tb,3*t2-2*t)));
      const Ring r=ring(p,add(mul(pts[s].c,1-t),mul(pts[s+1].c,t)),norm(d));
      if(s==0&&j==0) { cap(r);prev=r;continue; }
      for(int k=0;k<kSides;++k) {
        const int k1=(k+1)%kSides;
        if(std::max({prev.facing[k],prev.facing[k1],r.facing[k],r.facing[k1]})<=0.0f) continue;  // back half
        const Vertex p0{add(prev.p,prev.offset[k]),shade(prev,k)},p1{add(prev.p,prev.offset[k1]),shade(prev,k1)};
        const Vertex q0{add(r.p,r.offset[k]),shade(r,k)},q1{add(r.p,r.offset[k1]),shade(r,k1)};
        v.insert(v.end(),{p0,q0,q1,p0,q1,p1});
      }
      prev=r;
    }
  }
  cap(prev);
}
inline void guide_ribbons(std::vector<Vertex>& v, V viewer, bool onTop=false, bool translucent=false) {
  std::array<Guide,kGuideChannels> gs;
  { std::lock_guard lock(guideMutex);gs=guides; }
  for(const Guide& g:gs) {
    if(!guide_fresh(g) || ((g.flags&kGuideTranslucent)!=0)!=translucent) continue;
    if(!translucent && ((g.flags&kGuideOnTop)!=0)!=onTop) continue;
    if((g.flags&kGuideTube)&&(g.flags&kGuideSmooth)) { smooth_line(v,g,viewer);continue; }
    const float w=std::clamp(g.halfWidth,0.001f,0.05f);
    for(uint32_t i=0;i<g.count;++i) {
      V a{g.points[i*6+0],g.points[i*6+1],g.points[i*6+2]};
      V b{g.points[i*6+3],g.points[i*6+4],g.points[i*6+5]};
      const V d=sub(b,a);
      if(dot(d,d)<1e-8f) continue;
      if(g.flags&kGuideQuad) {
        V c0,c1;
        if(std::abs(d[1])>1e-5f) { c0={b[0],a[1],b[2]}; c1={a[0],b[1],a[2]}; }
        else { c0={b[0],a[1],a[2]}; c1={a[0],a[1],b[2]}; }
        if(g.flags&kGuideWood) {
          const bool vertical=std::abs(d[1])>1e-5f;
          V along=vertical?V{d[0],0,d[2]}:V{1,0,0};
          along=norm(along);
          const auto uv=[&](V p) -> V {
            const V o=sub(p,a);
            return vertical?V{dot(o,along),o[1],-1.0f}:V{o[0],o[2],-1.0f};
          };
          const V ua=uv(a),ub=uv(b),u0=uv(c0),u1=uv(c1);
          v.insert(v.end(),{{a,ua},{c0,u0},{b,ub},{a,ua},{b,ub},{c1,u1},
                            {a,ua},{b,ub},{c0,u0},{a,ua},{c1,u1},{b,ub}});
          continue;
        }
        triangle(v,a,c0,b,g.colors[i]);
        triangle(v,a,b,c1,g.colors[i]);
        triangle(v,a,b,c0,g.colors[i]);
        triangle(v,a,c1,b,g.colors[i]);
        continue;
      }
      if(g.flags&kGuideLift) {
        // The ribbon's corners are computed first (below, from the flat a-b), then lifted.
        const V side=mul(norm(cross(d,{0,1,0})),w);
        const auto lift=[&](V p) {
          const V toViewer=sub(viewer,p);
          const float len=std::sqrt(dot(toViewer,toViewer));
          return len>kGuideLiftMeters*2 ? add(p,mul(toViewer,kGuideLiftMeters/len)) : p;
        };
        const V a0=lift(sub(a,side)),a1=lift(add(a,side)),b0=lift(sub(b,side)),b1=lift(add(b,side));
        triangle(v,a0,a1,b1,g.colors[i]);
        triangle(v,a0,b1,b0,g.colors[i]);
        continue;
      }
      if(g.flags&kGuideTube) {
        const V mid=mul(add(a,b),0.5f);
        const float r=(g.flags&kGuideTranslucent)
                          ? std::clamp(g.halfWidth,0.001f,0.02f)
                          : std::max(0.004f,std::clamp(g.halfWidth,0.0f,0.02f)*std::sqrt(dot(mid,mid)));
        if (g.flags&kGuideTranslucent) {
          beam_tube(v,a,b,r,g.colors[i],viewer,32);
        } else {
          tube(v,a,b,r,g.colors[i],6);
        }
        continue;
      }
      const V side=mul(norm(cross(d,{0,1,0})),w);
      triangle(v,sub(a,side),add(a,side),add(b,side),g.colors[i]);
      triangle(v,sub(a,side),add(b,side),sub(b,side),g.colors[i]);
    }
  }
}
// onTopFirst (optional): the index of the first kGuideOnTop vertex, or the end of opaque vertices.
// translucentFirst (optional): the index of the first kGuideTranslucent vertex, or vertices.size().
inline void build_geometry(const AuroraCockpit& cockpit, std::vector<Vertex>& vertices, size_t* onTopFirst=nullptr,
                           size_t* translucentFirst=nullptr) {
  if(onTopFirst) *onTopFirst=SIZE_MAX;
  if(translucentFirst) *translucentFirst=SIZE_MAX;
  vertices.clear();vertices.reserve(12000);
  // The viewer for kGuideLift: the midpoint of the eyes in the seat frame (eye = -R^T t of eyeFromSeat).
  V viewer{0,0,0};
  for(uint32_t e=0;e<AURORA_STEREO_EYE_COUNT;++e) {
    const float* m=cockpit.eyeFromSeat[e];
    for(int c=0;c<3;++c) viewer[c]-=(m[0*4+c]*m[3]+m[1*4+c]*m[7]+m[2*4+c]*m[11])/AURORA_STEREO_EYE_COUNT;
  }
  if(!std::isfinite(viewer[0])||!std::isfinite(viewer[1])||!std::isfinite(viewer[2])) viewer={0,0,0};
  guide_ribbons(vertices,viewer,false,false);
  std::array<std::shared_ptr<const HandMesh>,2> current;
  { std::lock_guard lock(meshMutex);current=meshes; }
  // A hand the headset shows as the wearer's own (hidden, the Vision Pro) gets none here.
  for(int side=0;side<2;++side) if(cockpit.hands[side].tracked && !cockpit.hands[side].hidden) {
    const auto& hand=cockpit.hands[side];
    const bool joints=hand.jointsValid && joints_finite(hand);
    if(kMiiHands) mii_hand(vertices,hand,joints);
    else if(current[side]) joints ? tracked_hand(vertices,hand,*current[side]) : runtime_hand(vertices,hand,*current[side]);
    else if(joints) joint_skeleton(vertices,hand);
    else glove(vertices,hand,side);
  }
  if(onTopFirst) *onTopFirst=vertices.size();
  guide_ribbons(vertices,viewer,true,false);
  if(translucentFirst) *translucentFirst=vertices.size();
  guide_ribbons(vertices,viewer,false,true);
}
inline std::vector<Vertex> geometry(const AuroraCockpit& cockpit) {
  std::vector<Vertex> result;build_geometry(cockpit,result);return result;
}
inline std::atomic<uint64_t> meshRevision{1};
inline std::vector<Vertex> frameVertices;
inline size_t frameOnTopFirst=0;  // frameVertices[onTop..translucent) are kGuideOnTop
inline size_t frameTranslucentFirst=0;  // frameVertices[translucent..end) are kGuideTranslucent
inline AuroraCockpit cachedCockpit{};
inline uint64_t cachedMeshRevision=0;
inline uint64_t cachedGuideKey=0;
inline wgpu::RenderPipeline pipeline;
// Both eyes at once in a multiview pass (gfx/stereo_multiview.hpp): the same with each eye's vertices
// in a vertex buffer slot of its own, rebuilt with `pipeline`.
inline wgpu::RenderPipeline multiviewPipeline;
inline wgpu::RenderPipeline translucentPipeline;
inline wgpu::RenderPipeline translucentLatePipeline;
inline wgpu::RenderPipeline translucentLateMultiviewPipeline;
// Translucent guides skipped by a render inside a replay pass (existingPass), owed by render_translucent_late.
inline std::array<bool,2> translucentPending{};
inline bool translucentPendingMultiview=false;
inline wgpu::RenderPipeline translucentMultiviewPipeline;
struct SceneDepth {
  float z=0, constant=0;
  bool valid=false;
};
inline uint32_t pipelineSamples=0;
inline bool pipelineReversedDepth=false;
inline wgpu::TextureFormat pipelineFormat{}, pipelineDepthFormat{};
inline std::array<wgpu::Buffer,2> vertexBuffers;
inline std::array<uint64_t,2> vertexCapacity{};
inline void shutdown() { pipeline=nullptr;multiviewPipeline=nullptr;translucentPipeline=nullptr;translucentMultiviewPipeline=nullptr;translucentLatePipeline=nullptr;translucentLateMultiviewPipeline=nullptr;translucentPending={};translucentPendingMultiview=false;pipelineSamples=0;vertexBuffers={};vertexCapacity={};cachedMeshRevision=0;frameVertices.clear(); }
// The pipeline for an eye target's attachments and depth direction; the multiview one takes both eyes'
// vertices as two vertex buffers and draws the view's.
// late: a translucent pipeline drawn after the virtual screen (render_translucent_late), with no depth test:
// the screen's draws have replaced the eye's depth by then.
inline wgpu::RenderPipeline make_pipeline(const ReplayTarget& target,bool reversedDepth,bool multiview,bool translucent=false,bool late=false) {
  using namespace webgpu;
  const auto format=g_graphicsConfig.surfaceConfiguration.format;
  wgpu::ShaderSourceWGSL source{};
  if(translucent) {
    source.code=multiview?R"(
      enable chromium_experimental_multiview;
      struct Out { @builtin(position) position: vec4f, @location(0) color: vec3f };
      @vertex fn vs(@builtin(view_index) view: u32, @location(0) position0: vec4f, @location(1) color0: vec3f,
                    @location(2) position1: vec4f, @location(3) color1: vec3f) -> Out {
        var o: Out; let right = view == 1u;
        o.position=select(position0, position1, right); o.color=select(color0, color1, right); return o;
      }
      @fragment fn fs(i: Out) -> @location(0) vec4f { return vec4f(i.color,0.50); }
    )":R"(
      struct Out { @builtin(position) position: vec4f, @location(0) color: vec3f };
      @vertex fn vs(@location(0) position: vec4f, @location(1) color: vec3f) -> Out {
        var o: Out; o.position=position; o.color=color; return o;
      }
      @fragment fn fs(i: Out) -> @location(0) vec4f { return vec4f(i.color,0.50); }
    )";
  } else {
    source.code=multiview?R"(
      enable chromium_experimental_multiview;
      struct Out { @builtin(position) position: vec4f, @location(0) color: vec3f };
      @vertex fn vs(@builtin(view_index) view: u32, @location(0) position0: vec4f, @location(1) color0: vec3f,
                    @location(2) position1: vec4f, @location(3) color1: vec3f) -> Out {
        var o: Out; let right = view == 1u;
        o.position=select(position0, position1, right); o.color=select(color0, color1, right); return o;
      }
      fn wood(u: f32, v: f32) -> vec3f {
        let plank = fract(v / 0.09);
        let groove = smoothstep(0.0, 0.14, plank) * (1.0 - smoothstep(0.86, 1.0, plank));
        let blot = 0.5 + 0.5 * sin(u * 1.7 + sin(v * 2.3) * 1.5) * sin(v * 1.1 + u * 0.45);
        let base = mix(vec3f(0.50, 0.27, 0.12), vec3f(0.85, 0.54, 0.27), blot);
        return base * (0.70 + 0.30 * groove);
      }
      fn shade(c: vec3f) -> vec3f { return select(c, wood(c.x, c.y), c.z < -0.5); }
      @fragment fn fs(i: Out) -> @location(0) vec4f { return vec4f(shade(i.color),1); }
    )":R"(
      struct Out { @builtin(position) position: vec4f, @location(0) color: vec3f };
      @vertex fn vs(@location(0) position: vec4f, @location(1) color: vec3f) -> Out {
        var o: Out; o.position=position; o.color=color; return o;
      }
      fn wood(u: f32, v: f32) -> vec3f {
        let plank = fract(v / 0.09);
        let groove = smoothstep(0.0, 0.14, plank) * (1.0 - smoothstep(0.86, 1.0, plank));
        let blot = 0.5 + 0.5 * sin(u * 1.7 + sin(v * 2.3) * 1.5) * sin(v * 1.1 + u * 0.45);
        let base = mix(vec3f(0.50, 0.27, 0.12), vec3f(0.85, 0.54, 0.27), blot);
        return base * (0.70 + 0.30 * groove);
      }
      fn shade(c: vec3f) -> vec3f { return select(c, wood(c.x, c.y), c.z < -0.5); }
      @fragment fn fs(i: Out) -> @location(0) vec4f { return vec4f(shade(i.color),1); }
    )";
  }
  wgpu::ShaderModuleDescriptor md{};md.nextInChain=&source;md.label=translucent?"VR cockpit translucent":"VR cockpit hands";
  auto shader=g_device.CreateShaderModule(&md);
  const wgpu::VertexAttribute attrs[]={{.format=wgpu::VertexFormat::Float32x4,.offset=0,.shaderLocation=0},
    {.format=wgpu::VertexFormat::Float32x3,.offset=16,.shaderLocation=1}};
  const wgpu::VertexAttribute attrsRight[]={{.format=wgpu::VertexFormat::Float32x4,.offset=0,.shaderLocation=2},
    {.format=wgpu::VertexFormat::Float32x3,.offset=16,.shaderLocation=3}};
  const wgpu::VertexBufferLayout layouts[]={{.arrayStride=28,.attributeCount=2,.attributes=attrs},
    {.arrayStride=28,.attributeCount=2,.attributes=attrsRight}};
  const wgpu::BlendState blendState{
      .color={.operation=wgpu::BlendOperation::Add,.srcFactor=wgpu::BlendFactor::SrcAlpha,.dstFactor=wgpu::BlendFactor::OneMinusSrcAlpha},
      .alpha={.operation=wgpu::BlendOperation::Add,.srcFactor=wgpu::BlendFactor::One,.dstFactor=wgpu::BlendFactor::OneMinusSrcAlpha},
  };
  const wgpu::ColorTargetState color{.format=format,.blend=translucent?&blendState:nullptr};
  const wgpu::FragmentState fragment{.module=shader,.entryPoint="fs",.targetCount=1,.targets=&color};
  const bool stencil=target.depthFormat==wgpu::TextureFormat::Depth24PlusStencil8;
  const wgpu::StencilFaceState mark{.compare=wgpu::CompareFunction::Always,
    .passOp=(stencil&&!translucent)?wgpu::StencilOperation::Replace:wgpu::StencilOperation::Keep};
  const wgpu::DepthStencilState depth{.format=target.depthFormat,.depthWriteEnabled=!translucent,
    .depthCompare=late?wgpu::CompareFunction::Always:reversedDepth?wgpu::CompareFunction::GreaterEqual:wgpu::CompareFunction::LessEqual,
    .stencilFront=mark,.stencilBack=mark,.stencilReadMask=1,.stencilWriteMask=(stencil&&!translucent)?1u:0u};
  wgpu::RenderPipelineDescriptor desc{};desc.label=multiview?(translucent?"VR cockpit translucent (multiview)":"VR cockpit (multiview)"):(translucent?"VR cockpit translucent":"VR cockpit");
  desc.vertex={.module=shader,.entryPoint="vs",.bufferCount=multiview?2u:1u,.buffers=layouts};
  desc.fragment=&fragment;desc.depthStencil=&depth;desc.multisample.count=target.msaaSamples;
  desc.primitive.topology=wgpu::PrimitiveTopology::TriangleList;
#if defined(WGPU_DAWN_RENDER_PIPELINE_MULTIVIEW_INIT)
  wgpu::DawnRenderPipelineMultiview viewMask{};viewMask.viewMask=stereo_multiview::kViewMask;
  if(multiview) desc.nextInChain=&viewMask;
#else
  if(multiview) return {};
#endif
  return g_device.CreateRenderPipeline(&desc);
}
inline void ensure_pipelines(const ReplayTarget& target,bool reversedDepth,bool multiview) {
  const auto format=webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if(!pipeline||pipelineSamples!=target.msaaSamples||pipelineFormat!=format||pipelineReversedDepth!=reversedDepth||pipelineDepthFormat!=target.depthFormat) {
    pipeline=make_pipeline(target,reversedDepth,false,false);multiviewPipeline=nullptr;
    translucentPipeline=make_pipeline(target,reversedDepth,false,true);translucentMultiviewPipeline=nullptr;
    translucentLatePipeline=make_pipeline(target,reversedDepth,false,true,true);translucentLateMultiviewPipeline=nullptr;
    pipelineSamples=target.msaaSamples;pipelineFormat=format;pipelineReversedDepth=reversedDepth;pipelineDepthFormat=target.depthFormat;
  }
  if(multiview&&!multiviewPipeline) multiviewPipeline=make_pipeline(target,reversedDepth,true,false);
  if(multiview&&!translucentMultiviewPipeline) translucentMultiviewPipeline=make_pipeline(target,reversedDepth,true,true);
  if(multiview&&!translucentLateMultiviewPipeline) translucentLateMultiviewPipeline=make_pipeline(target,reversedDepth,true,true,true);
}
// The share of the depth range kept for overlay geometry nearer than the scene's near plane.
inline constexpr float kNearDepthShare=0.001f;
// Writes the eye's clip-space vertices into its buffer; null when there is nothing to draw.
inline const wgpu::Buffer* upload_eye_vertices(const StereoReplayFrame& frame,uint32_t eye,SceneDepth sceneDepth) {
  using namespace webgpu;
  const auto revision=meshRevision.load();
  const auto guideKey=guide_key();
  if(cachedMeshRevision!=revision || cachedGuideKey!=guideKey ||
     std::memcmp(&cachedCockpit,&frame.cockpit,sizeof(AuroraCockpit))!=0) {
    build_geometry(frame.cockpit,frameVertices,&frameOnTopFirst,&frameTranslucentFirst);
    cachedCockpit=frame.cockpit;cachedMeshRevision=revision;cachedGuideKey=guideKey;
  }
  const auto& vertices=frameVertices;
  if(vertices.empty()) return nullptr;
  struct ClipVertex { float p[4]; V color; };
  static std::vector<ClipVertex> clip;
  clip.resize(vertices.size());
  const auto& projection=frame.eyes[eye].projection;
  // Where the scene's depth mapping reaches the nearest depth, in metres from the eye.
  const bool reversedDepth=sceneDepth.constant>0;
  const float nearSlope=sceneDepth.z+(reversedDepth?1.0f:0.0f);
  const float nearDistance=nearSlope!=0?sceneDepth.constant/(nearSlope*std::max(frame.cockpit.unitsPerMeter,0.001f)):0.0f;
  for(size_t i=0;i<clip.size();++i) {
    const auto p=point(frame.cockpit.eyeFromSeat[eye],vertices[i].position);
    // The game's near plane can sit beyond a close hand. Everything nearer than it goes into the nearest
    // kNearDepthShare of the depth range, still in order of distance: with one depth for all of it, a
    // hand's far side showed through its near side in patches (user, 2026-12-26: menu hands).
    const float z=sceneDepth.z*p[2]+sceneDepth.constant/std::max(frame.cockpit.unitsPerMeter,0.001f);
    const float w=-p[2];
    // kGuideOnTop: the nearest depth (0, or w with reversed depth); behind the eye it stays clipped.
    const float front=std::max(w,0.0f);
    float zc;
    if(i>=frameOnTopFirst && i<frameTranslucentFirst) {
      zc=reversedDepth?front:0.0f;
    } else {
      const float share=front*kNearDepthShare*(nearDistance>0?std::min(front/nearDistance,1.0f):1.0f);
      zc=reversedDepth?std::clamp(z,0.0f,front-share):std::clamp(z,share,front);
    }
    clip[i]={{projection.m0[0]*p[0]+projection.m0[2]*p[2],projection.m1[1]*p[1]+projection.m1[2]*p[2],
      zc,w},vertices[i].color};
  }
  const uint64_t bytes=clip.size()*sizeof(ClipVertex);
  if (!vertexBuffers[eye] || vertexCapacity[eye]<bytes) {
    vertexCapacity[eye]=(bytes+65535)&~uint64_t(65535);
    const wgpu::BufferDescriptor bd{.label="VR cockpit vertices",.usage=wgpu::BufferUsage::Vertex|wgpu::BufferUsage::CopyDst,
      .size=vertexCapacity[eye]};
    vertexBuffers[eye]=g_device.CreateBuffer(&bd);
  }
  g_queue.WriteBuffer(vertexBuffers[eye],0,clip.data(),bytes);
  return &vertexBuffers[eye];
}
inline void render(wgpu::CommandEncoder& cmd,const StereoReplayFrame& frame,uint32_t eye,SceneDepth sceneDepth={},
                   const wgpu::RenderPassEncoder* existingPass=nullptr) {
  if(!frame.cockpit.active || !sceneDepth.valid) return;
  const auto& target=frame.eyes[eye].target;
  // The guest can reverse its viewport depth independently of Aurora's
  // global reversed-Z convention. The final 1/d coefficient is authoritative.
  const bool reversedDepth=sceneDepth.constant>0;
  ensure_pipelines(target,reversedDepth,false);
  const wgpu::Buffer* buffer=upload_eye_vertices(frame,eye,sceneDepth);
  if(!buffer) return;
  const wgpu::RenderPassColorAttachment attachment{.view=target.colorView,.resolveTarget=target.resolveView,
    .loadOp=wgpu::LoadOp::Load,.storeOp=wgpu::StoreOp::Store};
  const wgpu::RenderPassDepthStencilAttachment depth{.view=target.depthView,.depthLoadOp=wgpu::LoadOp::Load,
    .depthStoreOp=wgpu::StoreOp::Store,.depthClearValue=1.0f,
    .stencilLoadOp=target.depthFormat==wgpu::TextureFormat::Depth24PlusStencil8?wgpu::LoadOp::Load:wgpu::LoadOp::Undefined,
    .stencilStoreOp=target.depthFormat==wgpu::TextureFormat::Depth24PlusStencil8?wgpu::StoreOp::Store:wgpu::StoreOp::Undefined};
  const wgpu::RenderPassDescriptor pd{.label="VR cockpit overlay",.colorAttachmentCount=1,.colorAttachments=&attachment,.depthStencilAttachment=&depth};
  auto pass=existingPass?*existingPass:cmd.BeginRenderPass(&pd);
  pass.SetViewport(0,0,float(target.size.width),float(target.size.height),0,1);
  pass.SetScissorRect(0,0,target.size.width,target.size.height);
  // Mark only depth-visible samples; later virtual-screen draws test for zero.
  pass.SetStencilReference(1);
  if(buffer) {
    if(frameTranslucentFirst>0) {
      pass.SetPipeline(pipeline);pass.SetVertexBuffer(0,*buffer);pass.Draw(static_cast<uint32_t>(frameTranslucentFirst));
    }
    // Inside a replay pass the virtual screen (menu, pointer) is still to come and would cover the
    // translucent guides, which mark no stencil (user, 2026-12-21: "The trace line is drawn under the sports
    // and pointer on the menu"): they are drawn last instead, by render_translucent_late.
    if(frameTranslucentFirst<frameVertices.size()) {
      if(existingPass) {
        translucentPending[eye]=true;
      } else {
        pass.SetPipeline(translucentPipeline);pass.SetVertexBuffer(0,*buffer);
        pass.Draw(static_cast<uint32_t>(frameVertices.size()-frameTranslucentFirst),1,static_cast<uint32_t>(frameTranslucentFirst));
      }
    }
  }
  pass.SetStencilReference(0);
  if(!existingPass) pass.End();
}
// Both eyes at once in a multiview pass over the two-layer targets (StereoReplayFrame::multiview): each
// eye's vertices in a vertex buffer slot of its own, the shader drawing the view's.
inline void render_multiview(wgpu::CommandEncoder& cmd,const StereoReplayFrame& frame,SceneDepth sceneDepth={},
                             const wgpu::RenderPassEncoder* existingPass=nullptr) {
  if(!frame.cockpit.active || !sceneDepth.valid || !frame.multiview) return;
  const auto& target=frame.eyes[0].target;
  const bool reversedDepth=sceneDepth.constant>0;
  ensure_pipelines(target,reversedDepth,true);
  if(!multiviewPipeline || !translucentMultiviewPipeline) return;
  const wgpu::Buffer* left=upload_eye_vertices(frame,0,sceneDepth);
  const wgpu::Buffer* right=upload_eye_vertices(frame,1,sceneDepth);
  const bool hasGeometry=left&&right;
  if(!hasGeometry) return;
#if defined(WGPU_DAWN_RENDER_PASS_MULTIVIEW_INIT)
  const bool stencil=target.depthFormat==wgpu::TextureFormat::Depth24PlusStencil8;
  const wgpu::RenderPassColorAttachment attachment{.view=frame.multiviewColorView,
    .loadOp=wgpu::LoadOp::Load,.storeOp=wgpu::StoreOp::Store};
  const wgpu::RenderPassDepthStencilAttachment depth{.view=frame.multiviewDepthView,.depthLoadOp=wgpu::LoadOp::Load,
    .depthStoreOp=wgpu::StoreOp::Store,.depthClearValue=1.0f,
    .stencilLoadOp=stencil?wgpu::LoadOp::Load:wgpu::LoadOp::Undefined,
    .stencilStoreOp=stencil?wgpu::StoreOp::Store:wgpu::StoreOp::Undefined};
  wgpu::DawnRenderPassMultiview viewMask{};viewMask.viewMask=stereo_multiview::kViewMask;
  const wgpu::RenderPassDescriptor pd{.nextInChain=&viewMask,.label="VR cockpit overlay (multiview)",
    .colorAttachmentCount=1,.colorAttachments=&attachment,.depthStencilAttachment=&depth};
  auto pass=existingPass?*existingPass:cmd.BeginRenderPass(&pd);
  pass.SetViewport(0,0,float(target.size.width),float(target.size.height),0,1);
  pass.SetScissorRect(0,0,target.size.width,target.size.height);
  pass.SetStencilReference(1);
  if(hasGeometry) {
    if(frameTranslucentFirst>0) {
      pass.SetPipeline(multiviewPipeline);pass.SetVertexBuffer(0,*left);pass.SetVertexBuffer(1,*right);
      pass.Draw(static_cast<uint32_t>(frameTranslucentFirst));
    }
    if(frameTranslucentFirst<frameVertices.size()) {
      if(existingPass) {
        translucentPendingMultiview=true;
      } else {
        pass.SetPipeline(translucentMultiviewPipeline);pass.SetVertexBuffer(0,*left);pass.SetVertexBuffer(1,*right);
        pass.Draw(static_cast<uint32_t>(frameVertices.size()-frameTranslucentFirst),1,static_cast<uint32_t>(frameTranslucentFirst));
      }
    }
  }
  pass.SetStencilReference(0);
  if(!existingPass) pass.End();
#else
  (void)cmd;(void)existingPass;(void)hasGeometry;
#endif
}
// The translucent guides a render inside a replay pass left out, drawn over everything the eye drew (the
// virtual screen included), in the eye's last render pass. Same vertex buffers as that render.
inline void render_translucent_late(const wgpu::RenderPassEncoder& pass,const StereoReplayFrame& frame,uint32_t eye) {
  if(eye>=2 || !translucentPending[eye]) return;
  translucentPending[eye]=false;
  if(!translucentLatePipeline || !vertexBuffers[eye] || frameTranslucentFirst>=frameVertices.size()) return;
  const auto& target=frame.eyes[eye].target;
  pass.SetViewport(0,0,float(target.size.width),float(target.size.height),0,1);
  pass.SetScissorRect(0,0,target.size.width,target.size.height);
  pass.SetStencilReference(0);
  pass.SetPipeline(translucentLatePipeline);pass.SetVertexBuffer(0,vertexBuffers[eye]);
  pass.Draw(static_cast<uint32_t>(frameVertices.size()-frameTranslucentFirst),1,static_cast<uint32_t>(frameTranslucentFirst));
}
inline void render_translucent_late_multiview(const wgpu::RenderPassEncoder& pass,const StereoReplayFrame& frame) {
  if(!translucentPendingMultiview) return;
  translucentPendingMultiview=false;
  if(!translucentLateMultiviewPipeline || !vertexBuffers[0] || !vertexBuffers[1] ||
     frameTranslucentFirst>=frameVertices.size()) return;
  const auto& target=frame.eyes[0].target;
  pass.SetViewport(0,0,float(target.size.width),float(target.size.height),0,1);
  pass.SetScissorRect(0,0,target.size.width,target.size.height);
  pass.SetStencilReference(0);
  pass.SetPipeline(translucentLateMultiviewPipeline);pass.SetVertexBuffer(0,vertexBuffers[0]);pass.SetVertexBuffer(1,vertexBuffers[1]);
  pass.Draw(static_cast<uint32_t>(frameVertices.size()-frameTranslucentFirst),1,static_cast<uint32_t>(frameTranslucentFirst));
}
} // namespace aurora::gfx::cockpit
