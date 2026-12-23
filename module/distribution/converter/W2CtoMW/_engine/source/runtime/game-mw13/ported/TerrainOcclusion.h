#pragma once

// D3D9 answers are only used within the color pass that issued them. A
// pending query can survive a pass for recycling, never for visibility.
struct TerrainOcclusion {
    static constexpr size_t Capacity = 24;
    static constexpr unsigned CandidatesPerSection = 3;
    struct Stats {
        unsigned issued = 0, ready = 0, pending = 0, skipped = 0, errors = 0;
        uint64_t triangles = 0;
    };
    struct Quad {
        struct Vertex { float x, y, z, rhw; };
        Vertex vertices[4];
    };
    struct Slot {
        IDirect3DQuery9* query = nullptr;
        unsigned section = ~0u, ordinal = 0;
        bool pending = false;
    };
    struct SectionQueries {
        std::array<Slot*, CandidatesPerSection> slots{};
        unsigned count = 0;
    };
    struct Candidate {
        unsigned section, ordinal, indices;
        Quad quad;
    };

    std::array<Slot, Capacity> slots{};
    Stats stats{};
    bool enabled = false, unsupported = false;
    bool issuedThisPass = false;
    bool comparison = false;

    bool Active() {
        if (!comparison) return enabled;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (!comparisonStart) comparisonStart = now.QuadPart;
        const auto block = (now.QuadPart-comparisonStart)/(frequency.QuadPart*6);
        const bool active = block % 4 == 1 || block % 4 == 2;
        if (block != comparisonBlock) {
            comparisonBlock = block;
            Log("TERRAIN_OCCLUSION_TRIAL block=%lld enabled=%u qpc=%lld",
                block, unsigned(active), now.QuadPart);
        }
        return active;
    }

    void Reset() {
        for (auto& slot : slots) {
            if (slot.query) slot.query->Release();
            slot = {};
        }
        unsupported = false;
    }

    void BeginPass() {
        issuedThisPass = false;
        for (auto& slot : slots) {
            slot.section = ~0u;
            if (!slot.pending) continue;
            DWORD samples = 0;
            const auto result = slot.query->GetData(&samples, sizeof(samples), 0);
            if (result == S_FALSE) continue;
            slot.pending = false;
            if (result != S_OK) Forget(slot);
        }
    }

    static bool Project(const PageDraw& draw, const D3DMATRIX& clip,
                        const D3DVIEWPORT9& viewport, Quad& quad) {
        float left = 1.f, right = -1.f, low = 1.f, high = -1.f, nearDepth = 1.f;
        for (unsigned corner = 0; corner < 8; ++corner) {
            const float x = corner & 1 ? draw.maximum.x : draw.minimum.x;
            const float y = corner & 2 ? draw.maximum.y : draw.minimum.y;
            const float z = corner & 4 ? draw.maximum.z : draw.minimum.z;
            const float w = x*clip._14 + y*clip._24 + z*clip._34 + clip._44;
            if (!std::isfinite(w) || w <= 1.f) return false;
            const float nx = (x*clip._11 + y*clip._21 + z*clip._31 + clip._41) / w;
            const float ny = (x*clip._12 + y*clip._22 + z*clip._32 + clip._42) / w;
            const float nz = (x*clip._13 + y*clip._23 + z*clip._33 + clip._43) / w;
            if (!std::isfinite(nx) || !std::isfinite(ny) ||
                !std::isfinite(nz) || nz <= .0001f || nz >= 1.f) return false;
            left = std::min(left, nx);
            right = std::max(right, nx);
            low = std::min(low, ny);
            high = std::max(high, ny);
            nearDepth = std::min(nearDepth, nz);
        }
        if (left <= -1.f || right >= 1.f || low <= -1.f || high >= 1.f ||
            (right-left)*(high-low) > .6f) return false;
        // A padded screen rectangle at the nearest corner is a conservative
        // proxy for an AABB with all corners in front of the near plane.
        const float x0 = viewport.X + (left+1.f)*.5f*viewport.Width - 2.f;
        const float x1 = viewport.X + (right+1.f)*.5f*viewport.Width + 2.f;
        const float y0 = viewport.Y + (1.f-high)*.5f*viewport.Height - 2.f;
        const float y1 = viewport.Y + (1.f-low)*.5f*viewport.Height + 2.f;
        const float depth = viewport.MinZ + (nearDepth-.00005f)*(viewport.MaxZ-viewport.MinZ);
        quad = {{{x0,y0,depth,1.f},{x1,y0,depth,1.f},{x0,y1,depth,1.f},{x1,y1,depth,1.f}}};
        return true;
    }

    void Issue(std::map<unsigned, Section>::iterator section, Vec3 eye,
               const RenderFrustum& frustum, const D3DMATRIX& clip) {
        issuedThisPass = true;
        if (unsupported) return;
        if (!slots[0].query &&
            FAILED(device->CreateQuery(D3DQUERYTYPE_OCCLUSION, nullptr))) {
            unsupported = true;
            return;
        }
        D3DVIEWPORT9 viewport{};
        if (FAILED(device->GetViewport(&viewport)) || !viewport.Width || !viewport.Height ||
            viewport.MinZ >= viewport.MaxZ) return;
        IDirect3DSurface9* depthSurface = nullptr;
        if (FAILED(device->GetDepthStencilSurface(&depthSurface)) || !depthSurface) return;
        depthSurface->Release();

        std::array<Candidate, Capacity> candidates;
        size_t count = 0;
        unsigned remainingSections = 16;
        unsigned remainingDraws = 2500;
        for (; section != sections.end() && remainingSections && remainingDraws && count < Capacity; ++section) {
            const auto& [id, s] = *section;
            if (!s.page || !s.vb || Distance(s.header, eye) > 650.f*650.f ||
                !TerrainZoneVisible(id, eye)) continue;
            --remainingSections;
            std::array<Candidate, CandidatesPerSection> selected{};
            for (auto ordinal : s.page->order[0]) {
                if (!remainingDraws) break;
                --remainingDraws;
                const auto& draw = s.page->draws[ordinal];
                if (draw.indexCount < 900 || draw.indexCount <= selected.back().indices ||
                    !draw.texture || draw.texture == 0x57FC91B7 || draw.texture == 0xD2E09151 ||
                    draw.texture == 0x29D9478C || envNightOverlays.count(draw.texture)) continue;
                const auto material = MaterialOf(draw.texture);
                if (material.blend || material.usage == 1 || !frustum.Visible(draw.minimum, draw.maximum) ||
                    !DrawOverlapOwner(id, draw.owner, eye)) continue;
                Quad quad{};
                if (!Project(draw, clip, viewport, quad)) continue;
                Candidate candidate{id, ordinal, draw.indexCount, quad};
                for (auto& entry : selected) {
                    if (entry.indices < candidate.indices) std::swap(entry, candidate);
                }
            }
            for (const auto& entry : selected) {
                if (entry.indices && count < Capacity) candidates[count++] = entry;
            }
        }
        if (!count) return;

        IDirect3DStateBlock9* state = nullptr;
        if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state))) return;
        const bool proxyReady =
            SUCCEEDED(device->SetVertexShader(nullptr)) &&
            SUCCEEDED(device->SetPixelShader(nullptr)) &&
            SUCCEEDED(device->SetFVF(D3DFVF_XYZRHW)) &&
            SUCCEEDED(device->SetTexture(0, nullptr)) &&
            SUCCEEDED(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_DISABLE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_COLORWRITEENABLE, 0)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_STENCILENABLE, FALSE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_MULTISAMPLEMASK, 0xffffffff)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_DEPTHBIAS, 0)) &&
            SUCCEEDED(device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0));
        if (proxyReady) {
            size_t candidate = 0;
            for (auto& slot : slots) {
                if (candidate == count) break;
                if (slot.pending) continue;
                if (!slot.query && FAILED(device->CreateQuery(D3DQUERYTYPE_OCCLUSION, &slot.query))) {
                    if (worldLogEnabled) ++stats.errors;
                    break;
                }
                const auto& item = candidates[candidate++];
                const auto begin = slot.query->Issue(D3DISSUE_BEGIN);
                if (FAILED(begin)) { Forget(slot); continue; }
                const auto draw = device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2,
                    item.quad.vertices, sizeof(Quad::Vertex));
                const auto end = slot.query->Issue(D3DISSUE_END);
                if (FAILED(draw) || FAILED(end)) { Forget(slot); continue; }
                slot.section = item.section;
                slot.ordinal = item.ordinal;
                slot.pending = true;
                if (worldLogEnabled) ++stats.issued;
            }
        } else if (worldLogEnabled) {
            if (worldLogEnabled) ++stats.errors;
        }
        const auto restored = state->Apply();
        state->Release();
        if (FAILED(restored)) {
            ++stats.errors;
            for (auto& slot : slots) slot.section = ~0u;
        }
    }

    SectionQueries ForSection(unsigned id) {
        SectionQueries result;
        if (!issuedThisPass) return result;
        for (auto& slot : slots) {
            if (slot.section == id && slot.pending && result.count < result.slots.size())
                result.slots[result.count++] = &slot;
        }
        return result;
    }

    bool Skip(const SectionQueries& section, unsigned ordinal, unsigned indices) {
        for (unsigned i = 0; i < section.count; ++i) {
            auto& slot = *section.slots[i];
            if (slot.ordinal != ordinal) continue;
            DWORD samples = 0;
            const auto result = slot.query->GetData(&samples, sizeof(samples), 0);
            slot.section = ~0u;
            if (result == S_FALSE) {
                if (worldLogEnabled) ++stats.pending;
                return false;
            }
            slot.pending = false;
            if (result != S_OK) { Forget(slot); return false; }
            if (worldLogEnabled) ++stats.ready;
            if (samples) return false;
            if (worldLogEnabled) {
                ++stats.skipped;
                stats.triangles += indices / 3;
            }
            return true;
        }
        return false;
    }

private:
    long long comparisonStart = 0, comparisonBlock = -1;

    void Forget(Slot& slot) {
        if (slot.query) slot.query->Release();
        slot = {};
        if (worldLogEnabled) ++stats.errors;
    }
};

static TerrainOcclusion terrainOcclusion;
