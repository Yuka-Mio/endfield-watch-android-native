/**
 * @file watch_material_presentation.hpp
 * @brief Watch 场景材质批次呈现器 (WatchMaterialPresentation) 接口声明
 *
 * 负责将上游 SourceWatchFrameBuilder 生成的每帧 UI/3D 批次 (SourceWatchBatch)
 * 与 SourceScene 材质原型模板进行匹配、结构签名比对缓存及增量几何/材质状态提交，
 * 避免无结构变化时的重复管线重建，保障 120Hz-165Hz 高刷低 CPU 开销。
 *
 * 源自上游项目：https://github.com/DDDuoDuo/EndfieldHUD (MIT License)
 */
#pragma once
#include "core/source_watch_frame.hpp"
#include "native/source_scene.hpp"
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace endfield::native {
struct WatchPresentationStats {
    std::uint64_t frames{}, structuralCommits{}, geometryUpdates{}, labelUpdates{};
};

class WatchMaterialPresentation final {
public:
    explicit WatchMaterialPresentation(SourceScene&);
    void update(const core::source::SourceWatchFrame&, const SourceFrameParameters&);
    WatchPresentationStats stats() const noexcept { return stats_; }
    static std::array<float, 4> vertexTint(std::array<float, 4>, bool appliesAccent,
        const std::optional<std::array<float, 3>>& accent) noexcept;
private:
    struct Signature {
        std::string stateID, sourceNodeID, mesh, material;
        bool appliesAccent{};
        std::vector<std::pair<std::string, std::size_t>> uniforms;
        std::map<std::string, std::string, std::less<>> textures;
        bool image{};
    };
    SourceScene* scene_;
    std::vector<Signature> signature_;
    std::vector<SourceBatchState> states_;
    std::vector<std::size_t> frameSlots_;
    std::vector<std::uint64_t> geometryRevisions_;
    WatchPresentationStats stats_;
    bool sameStructure(std::span<const core::source::SourceWatchBatch>) const;
    const SourceBatchTemplate* findPrototype(const core::source::SourceWatchBatch&) const;
    static void writeState(SourceBatchState&, const core::source::SourceWatchBatch&, const SourceFrameParameters&);
};
} // namespace endfield::native
