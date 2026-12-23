#pragma once

// Compose in body-local space. Estimating a rotation from two transformed
// points near the world origin amplifies float rounding by the city offset.
static D3DMATRIX SourcePropPose(const D3DMATRIX& skin,const D3DMATRIX& rest,const D3DMATRIX& body){
 D3DMATRIX result=skin;
 for(unsigned row=0;row<4;row++){
  double vector[3]={-double(skin.m[row][1]),skin.m[row][2],skin.m[row][0]};
  const bool point=row==3;
  if(point)for(unsigned j=0;j<3;j++)vector[j]-=rest.m[3][j];
  double local[3]{},world[3]{};
  for(unsigned i=0;i<3;i++)
   for(unsigned j=0;j<3;j++)local[i]+=vector[j]*rest.m[i][j];
  for(unsigned j=0;j<3;j++){
   for(unsigned i=0;i<3;i++)world[j]+=local[i]*body.m[i][j];
   if(point)world[j]+=body.m[3][j];
  }
  result.m[row][0]=float(world[2]);result.m[row][1]=float(-world[0]);result.m[row][2]=float(world[1]);
 }
 return result;
}
