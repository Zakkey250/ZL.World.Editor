#include "roads/MwCarpSpline.h"
#include <stdexcept>

namespace roads {
bool SyncMwCarpSplines(const Network& network, const nfs::MwRoadGraph& graph,
                      nfs::MwCarpEdits& edits, bool create, std::wstring& error) {
    error.clear();
    try {
        auto draft = edits;
        auto bindings = draft.splines;
        draft.splines.clear();
        const auto require = [](bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); };
        for (auto it = bindings.begin(); it != bindings.end();) {
            const auto* segment = network.FindSegment(it->first);
            if (!segment || segment->a != it->second.roadA || segment->b != it->second.roadB || segment->routeOnly) {
                const auto nodes = it->second.nodes;
                if (!draft.detachedSplines.count(it->first)) {
                    for (size_t i = 1; i < nodes.size(); ++i) draft.Disconnect(graph,nodes[i-1],nodes[i]);
                    for (auto n : nodes) if (!draft.Degree(graph,n)) draft.DeleteNodes(graph,{n});
                }
                it = bindings.erase(it);
            } else ++it;
        }
        std::map<u32,u16> junctions;
        for (const auto& entry : bindings) {
            if (draft.detachedSplines.count(entry.first)) continue;
            junctions[entry.second.roadA] = entry.second.nodes.front();
            junctions[entry.second.roadB] = entry.second.nodes.back();
        }
        std::map<u16,Vec3> profileDirections;
        std::set<nfs::MwCarpEdits::Link> boundLinks;
        for (const auto& [id,binding] : bindings) {
            if (draft.detachedSplines.count(id)) continue;
            for(size_t i=1;i<binding.nodes.size();++i)
                boundLinks.insert(std::minmax(binding.nodes[i-1],binding.nodes[i]));
        }
        // The lane profile belongs to the node, while its orientation belongs
        // to each segment. Keep native junction profiles in their old frame.
        const auto oldFrame = [&](nfs::MwCarpEdits::Link link,bool second) {
            const auto curve=edits.CurveOf(graph,link);
            Vec3 frame=second ? curve.b-curve.d : curve.c-curve.a;
            if(edits.LaneOrientation(graph,link)&(second ? 0x200 : 0x400))frame=frame*-1.f;
            return frame;
        };
        for(const auto& [road,node] : junctions) {
            if(node>=graph.nodes.size()||node>=graph.links.size())continue;
            for(auto edge:graph.links[node]) {
                const auto ends=graph.edges[edge];const nfs::MwCarpEdits::Link link=std::minmax(ends[0],ends[1]);
                if(!draft.HasLink(graph,link)||boundLinks.count(link))continue;
                profileDirections[node]=oldFrame(link,node==link.second);break;
            }
        }
        std::map<u32,const Segment*> branchApproaches;
        for (const auto& road : network.Segments()) for (u32 end : {road.a,road.b})
            if (road.ArmAt(end)==BranchArm::Approach) branchApproaches[end]=&road;
        for (const auto& s : network.Segments()) {
            if (draft.detachedSplines.count(s.id)) continue;
            if (s.routeOnly || (!bindings.count(s.id) && (!create || draft.detachedSplines.count(s.id)))) continue;
            auto c = network.CurveOf(s);
            // Keep one native graph endpoint at the hub for all its directional lanes.
            c.p0 = c.p0 - s.branchAnchor[0]; c.p1 = c.p1 - s.branchAnchor[0];
            c.p2 = c.p2 - s.branchAnchor[1]; c.p3 = c.p3 - s.branchAnchor[1];
            const float reach = Length(c.p1-c.p0)+Length(c.p2-c.p1)+Length(c.p3-c.p2);
            require(std::isfinite(reach) && reach > .1f && reach < 25000,"Invalid spline length");
            const size_t pieces = size_t(std::max(1.f,std::ceil(reach/180.f)));
            require(pieces <= 128,"Spline is too long");
            auto& binding = bindings[s.id];
            if (binding.nodes.empty()) {
                binding.roadA = s.a; binding.roadB = s.b;
                const auto endpoint = [&](u32 road, Vec3 point) {
                    if (junctions.count(road)) return junctions.at(road);
                    const auto node = draft.AddNode(graph,point);
                    require(node != UINT16_MAX,"CARP node capacity exceeded");
                    junctions[road] = node; return node;
                };
                binding.nodes.push_back(endpoint(s.a,c.p0));
                for (size_t i=1; i<pieces; ++i) {
                    const auto node=draft.AddNode(graph,c.At(float(i)/float(pieces)));
                    require(node!=UINT16_MAX,"CARP node capacity exceeded");
                    binding.nodes.push_back(node);
                }
                binding.nodes.push_back(endpoint(s.b,c.p3));
            }
            if(binding.parameters.empty())for(size_t i=0;i<binding.nodes.size();++i)binding.parameters.push_back(float(i)/float(binding.nodes.size()-1));
            // Keep IDs stable; only insert interior points when extra reach
            // needs more native segments. Existing user connections stay put.
            while (binding.nodes.size() <= pieces) {
                size_t at=1;
                for(size_t i=2;i<binding.parameters.size();++i)if(binding.parameters[i]-binding.parameters[i-1]>binding.parameters[at]-binding.parameters[at-1])at=i;
                // Use the same exact split as the editor, including manual
                // curve corrections and the new point's locked spline anchor.
                draft.splines[s.id] = binding;
                const auto node = draft.Split(graph,{binding.nodes[at-1],binding.nodes[at]});
                require(node != UINT16_MAX,"CARP node capacity or segment split failed");
                binding = std::move(draft.splines.at(s.id));
                draft.splines.clear();
            }
            const auto& p = s.profile;
            require(p.lanesForward >= 0 && p.lanesBackward >= 0 && p.Lanes() <= 15 && p.Lanes() > 0 &&
                    std::isfinite(p.laneWidth) && p.laneWidth > 0,"Native CARP supports at most 15 lanes");
            const size_t count = binding.nodes.size()-1;
            std::vector<bool> flipped(count+1);
            for (size_t i = 0; i <= count; ++i) {
                const float t = binding.parameters[i];
                const auto node = binding.nodes[i];
                require(!draft.deletedNodes.count(node),"Linked CARP node was deleted");
                const auto offset = draft.splineNodeOffsets.find(node);
                draft.Move(graph,node,c.At(t) + (offset == draft.splineNodeOffsets.end() ? Vec3{} : offset->second));
                const auto tangent = c.Tangent(t);
                const auto ref = profileDirections.find(node);
                if (ref != profileDirections.end()) {
                    flipped[i] = Dot(ref->second,tangent) < 0;
                    // Native endpoint profiles are shared. A closed road must
                    // stay closed even when another road authored this node first.
                    if(!p.traffic && !draft.laneProfileOverrides.count(node)) {
                        auto profile=draft.Profile(graph,node);
                        for(auto& lane:profile.lanes)if((lane&15)==1)lane&=~15u;
                        draft.profiles[node]=profile;
                    }
                    continue;
                }
                if (draft.laneProfileOverrides.count(node)) {
                    // Preserve the edited profile's frame relative to this road,
                    // even when the native link's endpoint IDs reverse its order.
                    const size_t neighbor = i == count ? i - 1 : i + 1;
                    const u16 na = binding.nodes[std::min(i,neighbor)];
                    const u16 nb = binding.nodes[std::max(i,neighbor)];
                    const nfs::MwCarpEdits::Link link = std::minmax(na,nb);
                    const u16 bit = link.first == node ? 0x400 : 0x200;
                    flipped[i] = bool(draft.LaneOrientation(graph,link) & bit) != (na > nb);
                    profileDirections[node] = tangent * (flipped[i] ? -1.f : 1.f);
                    continue;
                }
                // All fork arms share a native node. Use its full-width approach
                // even when the continuation or one-lane ramp is visited first.
                const Segment* owner=&s;
                float at=t, shift=binding.laneShift;
                if(i==0 || i==count) {
                    const u32 end=i==0 ? s.a : s.b;
                    if(const auto it=branchApproaches.find(end);it!=branchApproaches.end()){
                        owner=it->second; at=owner->b==end ? 1.f : 0.f;
                        const auto bound=bindings.find(owner->id);
                        shift=bound==bindings.end() ? 0.f : bound->second.laneShift;
                    }
                }
                const Vec3 frame=owner==&s ? tangent : network.CurveOf(*owner).Tangent(at);
                profileDirections[node] = frame;
                flipped[i]=Dot(frame,tangent)<0;
                nfs::MwRoadGraph::LaneProfile profile{};
                for (int lane = 0; lane < owner->MaxForward()+owner->MaxBackward(); ++lane) {
                    if(owner->LaneSlotWidthAt(lane,at)<.02f)continue;
                    const bool forward = lane >= owner->MaxBackward();
                    const float lateral=owner->ShiftAt(at)+shift+owner->LaneCentreAt(lane,at);
                    const auto width = i32(std::round(owner->LaneSlotWidthAt(lane,at)*(8191.f/100.f)));
                    const auto offset = i32(std::round(lateral*(forward ? 1 : -1)*(8191.f/100.f)));
                    require(width > 0 && width <= 8191 && offset >= -8192 && offset <= 8191,"Lane offsets exceed native CARP range");
                    require(profile.count<15,"Too many native CARP lanes");
                    profile.lanes[profile.count++] = (owner->profile.traffic ? 1u : 0u) | (u32(width)<<4) | ((u32(offset)&0x3fff)<<18);
                    if(!forward)++profile.divider;
                }
                draft.profiles[node] = profile;
            }
            for (size_t i = 0; i < count; ++i) {
                const float a = binding.parameters[i], b = binding.parameters[i+1], dt = (b-a)/3;
                const auto na = binding.nodes[i], nb = binding.nodes[i+1];
                require(draft.HasLink(graph,{na,nb}) || draft.Connect(graph,na,nb),"CARP connection capacity exceeded");
                const auto link = std::minmax(na,nb);
                const auto correction = draft.splineCurveDeltas.find(link);
                const auto corrected = [&](u16 node, bool second, Vec3 position) {
                    if (const auto it = draft.splineNodeOffsets.find(node); it != draft.splineNodeOffsets.end()) position += it->second;
                    if (correction != draft.splineCurveDeltas.end()) position += correction->second[second ? 1 : 0];
                    return position;
                };
                draft.MoveHandle(graph,link,na > nb,corrected(na,na > nb,c.At(a)+c.Tangent(a)*dt));
                draft.MoveHandle(graph,link,na < nb,corrected(nb,na < nb,c.At(b)-c.Tangent(b)*dt));
                u16 flags = u16((flipped[i] ? 0x400 : 0) | (flipped[i+1] ? 0x200 : 0));
                if (na > nb) flags = u16((((flags&0x200)<<1)|((flags&0x400)>>1))^0x600);
                draft.laneOrientations[link] = flags;
            }
        }
        // Manually joined approach roads must use the regenerated endpoint's
        // frame too. Leaving their old flip bits can swap opposing traffic.
        std::set<nfs::MwCarpEdits::Link> links=draft.added;
        for(const auto& ends:graph.edges)links.insert(std::minmax(ends[0],ends[1]));
        std::set<nfs::MwCarpEdits::Link> generated;
        for(const auto& [id,binding]:bindings)if(!draft.detachedSplines.count(id))
            for(size_t i=1;i<binding.nodes.size();++i)generated.insert(std::minmax(binding.nodes[i-1],binding.nodes[i]));
        for(auto link:links) {
            if(generated.count(link)||!draft.HasLink(graph,link))continue;
            if(!draft.added.count(link)&&!profileDirections.count(link.first)&&!profileDirections.count(link.second))continue;
            if(draft.added.count(link))draft.AlignConnection(graph,link);
            const auto curve=draft.CurveOf(graph,link);
            auto flags=draft.LaneOrientation(graph,link);
            for(unsigned end=0;end<2;++end) {
                const auto node=end ? link.second : link.first;
                const auto frame=profileDirections.find(node);if(frame==profileDirections.end())continue;
                const auto tangent=end ? curve.b-curve.d : curve.c-curve.a;
                const u16 bit=end ? 0x200 : 0x400;
                if(Dot(frame->second,tangent)<0)flags|=bit;else flags&=~bit;
            }
            draft.laneOrientations[link]=flags;
        }
        const nfs::MwCarpEdits baseline;
        for(auto it=draft.laneOrientations.begin();it!=draft.laneOrientations.end();){
            if(!draft.added.count(it->first)&&it->second==baseline.LaneOrientation(graph,it->first))it=draft.laneOrientations.erase(it);
            else ++it;
        }
        draft.splines = std::move(bindings);
        edits = std::move(draft);
        return true;
    } catch (const std::exception& e) {
        error = L"Spline と CARP を連動できません: ";
        const std::string text(e.what()); error.append(text.begin(),text.end());
        return false;
    }
}
}
