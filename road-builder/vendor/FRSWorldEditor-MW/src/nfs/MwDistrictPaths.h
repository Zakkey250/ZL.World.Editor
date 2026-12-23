#pragma once
#include "nfs/ChunkReader.h"
#include "core/Math.h"
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace nfs {
// New indexed district links in previously empty cost cells also need native
// path regions. Match the path/visibility records used by the W2C bridge.
class MwDistrictPaths {
    using Bytes=std::vector<u8>;
    static constexpr u32 world=0x80034150,index=0x34151,polygons=0x34152,visibility=0x34153;
    struct Child { u32 id; Bytes bytes; };
    std::vector<Child> children;
    std::set<u16> used;
    std::multiset<u16> indexed;
    std::map<u16,Bytes> visible;
    std::map<u16,Aabb> bounds;
    Bytes templateRow;
    static void Need(bool ok) { if (!ok) throw std::runtime_error("Unsupported native district path records"); }
    template<class T> static void Push(Bytes& b,T v) {
        const auto at=b.size(); b.resize(at+sizeof(v)); std::memcpy(b.data()+at,&v,sizeof(v));
    }
    template<class T> static void Set(Bytes& b,size_t at,T v) {
        Need(at+sizeof(v)<=b.size()); std::memcpy(b.data()+at,&v,sizeof(v));
    }
    Bytes& Body(u32 id) {
        for (auto& child:children) if (child.id==id) return child.bytes;
        throw std::runtime_error("Missing district path table");
    }
    static Chunk Find(ByteSpan file) {
        ChunkReader reader(file,0); reader.SetSkipZeroPadding(false);
        Chunk c; while(reader.Next(c)) if (c.id==world) return c;
        throw std::runtime_error("Missing native path regions");
    }
    void Open(ByteSpan layout) {
        auto parent=Find(layout);
        ChunkReader reader(parent.raw,0); reader.SetSkipZeroPadding(false);
        Chunk c;
        while (reader.Next(c)) children.push_back({c.id,Bytes(c.raw.begin(),c.raw.end())});
        const auto& ids=Body(index); ByteSpan records{ids.data(),ids.size()};
        const auto count=records.read<u32>(4);
        Need(count<=65536 && 8ull+2ull*count<=ids.size());
        for (size_t i=0;i<count;++i) indexed.insert(records.read<u16>(8+2*i));
        used.insert(indexed.begin(),indexed.end());
        const auto& p=Body(polygons); ByteSpan rows{p.data(),p.size()};
        for(size_t at=0;at<p.size();) {
            Need(at+36<=p.size() && rows.read<u32>(at)==11 && rows.read<u32>(at+4)==11);
            used.insert(rows.read<u16>(at+8));
            const auto n=rows.read<u8>(at+10); at+=36+8*n; Need(n>=3 && at<=p.size());
        }
        const auto& v=Body(visibility); ByteSpan vr{v.data(),v.size()};
        for(size_t at=0;at<v.size();) {
            Need(at+20<=v.size());
            auto end=at+20+2*vr.read<u8>(at+15); Need(end<=v.size());
            const auto key=vr.read<u16>(at+12); used.insert(key);
            Need(visible.emplace(key,Bytes(v.begin()+at,v.begin()+end)).second);
            at=end;
        }
        templateRow=visible.at(2028);
        Need(templateRow.size()>=22);
    }
public:
    size_t Available(ByteSpan layout) {
        if (children.empty()) Open(layout);
        size_t count = 0;
        for (u16 key=1; key<2030; ++key) count += !used.count(key);
        return count;
    }
    u16 Allocate(ByteSpan layout) {
        if (children.empty()) Open(layout);
        for(u16 key=1;key<2030;++key) if (used.insert(key).second) {
            indexed.insert(key); bounds.emplace(key,Aabb{}); return key;
        }
        throw std::runtime_error("No native path region IDs remain for this district");
    }
    void Include(u16 key,const Aabb& box) { bounds.at(key).Add(box); }
    void Apply(Bytes& layout) {
        if (bounds.empty()) return;
        auto& ids=Body(index); ids.resize(std::max(ids.size(),8+2*indexed.size()));
        Set(ids,4,u32(indexed.size())); size_t cursor=8;
        for(auto key:indexed) {Set(ids,cursor,key);cursor+=2;}
        auto& p=Body(polygons);
        for(const auto& [key,box]:bounds) {
            const float l=box.min.x-10,r=box.max.x+10,b=box.min.y-10,t=box.max.y+10;
            Push(p,11u); Push(p,11u); Push(p,key); Push(p,u8(4)); Push(p,u8(0));
            for(float x:{l,b,r,t,(l+r)*.5f,(b+t)*.5f,l,b,r,b,r,t,l,t}) Push(p,x);
            auto row=templateRow; Set(row,12,key); row[14]=1;
            Set(row,16,u16(1)); Set(row,18,key); Set(row,20,u16(0));
            visible.emplace(key,std::move(row));
        }
        auto& list=Body(visibility); list.clear();
        for(const auto& [key,row]:visible) list.insert(list.end(),row.begin(),row.end());
        const auto parent=Find({layout.data(),layout.size()});
        size_t size=0; for(const auto& c:children) size+=8+c.bytes.size();
        ids.resize(ids.size()+((parent.raw.size-size)&127));
        Bytes body;
        for(const auto& c:children) { Push(body,c.id);Push(body,u32(c.bytes.size()));body.insert(body.end(),c.bytes.begin(),c.bytes.end()); }
        Bytes result(layout.begin(),layout.begin()+parent.headerOffset);
        Push(result,world); Push(result,u32(body.size())); result.insert(result.end(),body.begin(),body.end());
        result.insert(result.end(),layout.begin()+parent.headerOffset+8+parent.raw.size,layout.end());
        layout.swap(result);
    }
};
}
