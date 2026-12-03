/**
 * @file watch_material_presentation.cpp
 * @brief Watch 场景材质批次呈现、结构签名缓存与主题强调色混合实现
 *
 * 主要流程：
 * - vertexTint()：对标记了 appliesDesktopAccent 的终末地黄/金高亮顶点按桌面线性主题色重新着色；
 * - sameStructure()：逐帧校验批次结构签名（节点 ID / 网格 / 材质 / 贴图覆盖 / Uniform 布局），
 *   结构未变化时仅原地增量更新世界矩阵、颜色与动态几何修订号；
 * - findPrototype()：在 SourceScene 预解析材质模板中查找精确或兼容的着色器原型批次。
 *
 * 源自上游项目：https://github.com/DDDuoDuo/EndfieldHUD (MIT License)
 */
#include "watch_material_presentation.hpp"
#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace endfield::native {
namespace {
using Batch = core::source::SourceWatchBatch;
void need(bool value, const char* message) { if (!value) throw std::invalid_argument(message); }
SourceImageGeometryView image(const Batch& batch) { const auto& m = batch.geometry->mesh; return {m.positions, m.uv, m.indices}; }
std::string identity(const Batch& batch) { return "watch:" + batch.stateID; }
} // namespace

WatchMaterialPresentation::WatchMaterialPresentation(SourceScene& scene) : scene_(&scene) {}

std::array<float, 4> WatchMaterialPresentation::vertexTint(std::array<float, 4> c, bool enabled,
    const std::optional<std::array<float, 3>>& accent) noexcept {
    if (!enabled || !accent || !std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[2]) ||
        !std::isfinite((*accent)[0]) || !std::isfinite((*accent)[1]) || !std::isfinite((*accent)[2]) ||
        !(c[0] > 0 && c[1] >= c[0] * .25f && c[1] <= c[0] * 1.1f && c[2] >= 0 && c[2] < std::min(c[0], c[1]) * .5f)) return c;
    const float intensity = std::max(c[0], c[1]);
    for (unsigned i = 0; i < 3; ++i) c[i] = (*accent)[i] * intensity;
    return c;
}

bool WatchMaterialPresentation::sameStructure(std::span<const Batch> batches) const {
    if (stats_.structuralCommits == 0 || batches.size() != signature_.size()) return false;
    for (std::size_t i = 0; i < batches.size(); ++i) {
        const auto& b = batches[i];
        const auto& s = signature_[i];
        if (s.stateID != b.stateID || s.sourceNodeID != b.sourceNodeID || s.mesh != b.sourceMesh ||
            s.material != b.material || s.appliesAccent != b.appliesDesktopAccent || s.image != (b.geometry != nullptr) ||
            s.textures != b.textureOverrides || s.uniforms.size() != b.uniformOverrides.size()) return false;
        std::size_t u = 0;
        for (const auto& [name, value] : b.uniformOverrides) {
            if (s.uniforms[u].first != name || s.uniforms[u].second != value.size()) return false;
            ++u;
        }
    }
    return true;
}

const SourceBatchTemplate* WatchMaterialPresentation::findPrototype(const Batch& batch) const {
    const SourceBatchTemplate* fallback{};
    for (const auto& t : scene_->templates()) {
        if (t.material != batch.material || !t.logicalMetadataComplete) continue;
        if (!batch.geometry && t.originalState.sourceMesh != batch.sourceMesh) continue;
        bool compatible = true;
        for (const auto& required : t.originalState.uniformOverrides) {
            const auto found = batch.uniformOverrides.find(required.name);
            if (found == batch.uniformOverrides.end() || found->second.size() != required.value.size()) {
                compatible = false;
                break;
            }
        }
        if (!compatible) continue;
        for (const auto& [name, value] : batch.uniformOverrides) {
            bool found = false;
            for (const auto& pass : t.passes)
                for (const auto& buffer : pass.buffers)
                    for (const auto& field : buffer.fields)
                        if (field.name == name) { found = true; if (field.components != value.size()) compatible = false; }
            if (!found)
                for (const auto& original : t.originalState.uniformOverrides)
                    if (original.name == name) { found = original.value.size() == value.size(); break; }
            if (!found || !compatible) { compatible = false; break; }
        }
        if (!compatible) continue;
        for (const auto& [name, texture] : batch.textureOverrides) {
            (void)texture;
            bool found = false;
            for (const auto& pass : t.passes)
                for (const auto& binding : pass.textures)
                    found |= binding.name == name;
            if (!found) { compatible = false; break; }
        }
        if (!compatible) continue;
        if (t.originalState.sourceNodeID == batch.sourceNodeID && t.originalState.sourceMesh == batch.sourceMesh) return &t;
        if (!fallback) fallback = &t;
    }
    return fallback;
}

void WatchMaterialPresentation::writeState(SourceBatchState& state, const Batch& batch, const SourceFrameParameters& params) {
    state.world = batch.world;
    state.vertexColor = vertexTint(batch.color, batch.appliesDesktopAccent, params.desktopAccentLinear);
    state.visible = true;
    need(state.uniformOverrides.size() == batch.uniformOverrides.size(), "Source presentation uniform shape changed");
    std::size_t index = 0;
    for (const auto& [name, value] : batch.uniformOverrides) {
        auto& u = state.uniformOverrides[index++];
        need(u.name == name && u.value.size() == value.size(), "Source presentation uniform schema changed");
        std::copy(value.begin(), value.end(), u.value.begin());
    }
}

void WatchMaterialPresentation::update(const core::source::SourceWatchFrame& frame, const SourceFrameParameters& params) {
    // Filter to batches that have a compiled template in catalog.ehscene
    std::vector<const Batch*> valid;
    valid.reserve(frame.batches.size());
    if (stats_.structuralCommits == 0) {
        for (const auto& b : frame.batches) {
            if (findPrototype(b)) {
                valid.push_back(&b);
            } else {
                __android_log_print(ANDROID_LOG_WARN, "Y700_VK_WATCH",
                    "Skipping unbaked template: state=%s mat=%s mesh=%s",
                    b.stateID.c_str(), b.material.c_str(), b.sourceMesh.c_str());
            }
        }
    } else {
        for (const auto& b : frame.batches) {
            if (findPrototype(b)) valid.push_back(&b);
        }
    }

    // Check structure against filtered list
    bool same = (stats_.structuralCommits > 0 && valid.size() == signature_.size());
    for (std::size_t i = 0; same && i < valid.size(); ++i) {
        const auto& b = *valid[i];
        const auto& s = signature_[i];
        if (s.stateID != b.stateID || s.sourceNodeID != b.sourceNodeID || s.mesh != b.sourceMesh ||
            s.material != b.material || s.appliesAccent != b.appliesDesktopAccent || s.image != (b.geometry != nullptr) ||
            s.textures != b.textureOverrides || s.uniforms.size() != b.uniformOverrides.size()) {
            same = false;
            break;
        }
        std::size_t u = 0;
        for (const auto& [name, value] : b.uniformOverrides) {
            if (s.uniforms[u].first != name || s.uniforms[u].second != value.size()) { same = false; break; }
            ++u;
        }
    }

    if (!same) {
        std::vector<SourceAssembledBatch> submitted;
        submitted.reserve(valid.size());
        std::vector<Signature> nextSignature;
        nextSignature.reserve(valid.size());
        for (const auto* bp : valid) {
            const auto& batch = *bp;
            const auto& t = *findPrototype(batch);
            SourceAssembledBatch out;
            out.stateID = identity(batch);
            out.prototypeID = t.id;
            out.appliesDesktopAccent = batch.appliesDesktopAccent;
            out.state.sourceNodeID = batch.sourceNodeID;
            out.state.sourceMesh = batch.sourceMesh;
            out.state.material = batch.material;
            Signature signature{batch.stateID, batch.sourceNodeID, batch.sourceMesh, batch.material,
                                batch.appliesDesktopAccent, {}, batch.textureOverrides, batch.geometry != nullptr};
            for (const auto& [name, value] : batch.uniformOverrides) {
                out.state.uniformOverrides.push_back({name, value});
                signature.uniforms.emplace_back(name, value.size());
            }
            writeState(out.state, batch, params);
            if (batch.geometry) out.imageGeometry = image(batch);
            for (const auto& [name, texture] : batch.textureOverrides) out.textureOverrides.push_back({name, texture});
            submitted.push_back(std::move(out));
            nextSignature.push_back(std::move(signature));
        }
        scene_->assembleFrame(submitted, params);
        signature_ = std::move(nextSignature);
        states_.assign(scene_->batches().begin(), scene_->batches().end());
        frameSlots_.clear();
        geometryRevisions_.clear();
        frameSlots_.reserve(valid.size());
        geometryRevisions_.reserve(valid.size());
        const auto ids = scene_->stateIDs();
        for (const auto* bp : valid) {
            const auto& batch = *bp;
            const auto id = identity(batch);
            const auto i = std::find(ids.begin(), ids.end(), id);
            need(i != ids.end(), "Committed source identity is missing");
            frameSlots_.push_back(static_cast<std::size_t>(i - ids.begin()));
            geometryRevisions_.push_back(batch.geometry ? batch.geometry->revision : 0);
        }
        ++stats_.structuralCommits;
    } else {
        for (auto& s : states_) s.visible = false;
        for (std::size_t i = 0; i < valid.size(); ++i) {
            const auto& batch = *valid[i];
            auto& state = states_[frameSlots_[i]];
            writeState(state, batch, params);
            if (batch.geometry && geometryRevisions_[i] != batch.geometry->revision) {
                scene_->updateGeometry(scene_->stateIDs()[frameSlots_[i]], image(batch));
                geometryRevisions_[i] = batch.geometry->revision;
                ++stats_.geometryUpdates;
            }
        }
        scene_->update(states_, params);
    }
    ++stats_.frames;
}
} // namespace endfield::native
