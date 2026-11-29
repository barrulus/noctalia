#pragma once

#include "ui/signal.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

class AsyncTextureCache;

namespace GlyphTheme {

  struct Asset {
    std::string path;
    bool foreground = true;
    bool operator==(const Asset&) const = default;
  };

  // A local manifest maps semantic names to SVG files. Relative paths are
  // relative to the manifest, so a pack is independent of the shell package.
  class Pack {
  public:
    static std::optional<Pack> load(const std::string& manifest, std::string& error);
    std::optional<Asset> resolve(std::string_view name) const;
    void invalidateTextures(AsyncTextureCache& cache) const;

  private:
    std::unordered_map<std::string, Asset> m_assets;
  };

  // Call on the UI thread, initially and on explicit config reload. The cache
  // is application-owned and must outlive controls using the pack.
  void configure(const std::string& manifest, AsyncTextureCache* cache);
  std::optional<Asset> resolve(std::string_view name);
  Signal<>& changed();

} // namespace GlyphTheme
