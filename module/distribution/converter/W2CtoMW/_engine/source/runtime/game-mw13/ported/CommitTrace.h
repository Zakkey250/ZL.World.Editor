#pragma once
// Bounded, opt-in investigation. Record on the render thread, flush once after
// the ten-second window; disabled logging performs no queries or file writes.
struct CommitTraceRow {
 DWORD tick; unsigned frame,event,caller,target,viewId,surface,gpu,shadow,road,expected;
};
static CommitTraceRow commitTraceRows[32768]{};
static unsigned commitTraceCount=0,commitTraceFrame=0;
static DWORD commitTraceStart=0;
static bool commitTraceFlushed=false;
static void TraceCommitEvent(unsigned event,void* expected,void* caller){
 if(!commitTraceEnabled||!worldLogEnabled||commitTraceFlushed||!commitTraceStart||commitTraceCount>=32768)return;
 DWORD now=GetTickCount();if(now-commitTraceStart<50000||now-commitTraceStart>=60000)return;
 auto target=*reinterpret_cast<BYTE**>(0x982A20);auto dev=*reinterpret_cast<IDirect3DDevice9**>(0x982BDC);
 IDirect3DSurface9* gpu=nullptr;if(dev)dev->GetRenderTarget(0,&gpu);
 commitTraceRows[commitTraceCount++]={now,commitTraceFrame,event,unsigned(caller),unsigned(target),target?*reinterpret_cast<unsigned*>(target+4):~0u,target?*reinterpret_cast<unsigned*>(target+8):0u,unsigned(gpu),unsigned(worldPendingShadowTarget),unsigned(w2cPendingRoadTarget),unsigned(expected)};
 if(gpu)gpu->Release();
}
static void CommitTracePresent(){
 if(!commitTraceEnabled||!worldLogEnabled||commitTraceFlushed)return;
 if(!commitTraceStart)commitTraceStart=GetTickCount();
 TraceCommitEvent(0,nullptr,nullptr);++commitTraceFrame;
 if(GetTickCount()-commitTraceStart<60000)return;
 commitTraceFlushed=true;
 FILE* file=nullptr;fopen_s(&file,commitTracePath,"w");if(!file)return;
 fputs("tick,frame,event,caller,target,view_id,native_surface,gpu_surface,pending_shadow,pending_road,expected\n",file);
 for(unsigned i=0;i<commitTraceCount;++i){const auto& r=commitTraceRows[i];fprintf(file,"%lu,%u,%u,%08X,%08X,%u,%08X,%08X,%08X,%08X,%08X\n",r.tick,r.frame,r.event,r.caller,r.target,r.viewId,r.surface,r.gpu,r.shadow,r.road,r.expected);}
 fclose(file);
}
