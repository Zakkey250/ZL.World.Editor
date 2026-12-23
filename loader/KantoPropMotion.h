#pragma once

// The native solver owns the contact, gravity and rotation. The mounting
// hardware absorbs some of the impact before these parts become loose.
static void DampKantoFixture(NFSPluginSDK::MW05::IRigidBody* body,float dt){
 auto linear=body->GetLinearVelocity();
 auto spin=body->GetAngularVelocity();
 // MW's SDK names the vertical velocity z, and stores the axes in y,z,x order.
 const float planar=std::hypot(linear.x,linear.y);
 const float angular=std::hypot(spin.x,spin.y,spin.z);
 if(!std::isfinite(planar)||!std::isfinite(angular)||!std::isfinite(linear.z))return;
 if(planar>.3f||linear.z>1.8f){
  const float gain=planar>.3f?std::min(1.f,5.0f/planar)*std::exp(-1.6f*dt):1.f;
  linear.x*=gain;
  linear.y*=gain;
  linear.z=std::min(linear.z,1.8f);
  body->SetLinearVelocity(linear);
 }
 if(angular>3.8f){
  const float gain=3.8f/angular;
  spin.x*=gain;
  spin.y*=gain;
  spin.z*=gain;
  body->SetAngularVelocity(spin);
 }
}
