#include "ui/glyph_theme.h"

#include "core/log.h"
#include "render/core/async_texture_cache.h"
#include "render/text/glyph_registry.h"
#include "util/file_utils.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <unordered_set>
#include <utility>

namespace {
  constexpr Logger kLog("glyph-pack");
  GlyphTheme::Pack g_pack;

  bool codepointLiteral(std::string_view name) {
    return name.starts_with("U+") || name.starts_with("u+") || name.starts_with("0x") || name.starts_with("0X");
  }
} // namespace

std::optional<GlyphTheme::Pack> GlyphTheme::Pack::load(const std::string& manifest, std::string& error) {
  error.clear();
  try {
    const auto path = std::filesystem::absolute(FileUtils::expandUserPath(manifest));
    if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > 2 * 1024 * 1024) {
      error = "manifest is missing or exceeds 2 MiB";
      return std::nullopt;
    }
    std::ifstream stream(path);
    const auto json = nlohmann::json::parse(stream);
    if (json.value("version", 0) != 1 || !json.contains("glyphs") || !json.at("glyphs").is_object()) {
      error = "expected version 1 and a glyphs object";
      return std::nullopt;
    }
    if (json.at("glyphs").size() > 8192) {
      error = "too many glyph mappings";
      return std::nullopt;
    }
    Pack pack;
    for (const auto& [name, entry] : json.at("glyphs").items()) {
      if (name.empty()
          || codepointLiteral(name)
          || !entry.is_object()
          || !entry.contains("file")
          || !entry.at("file").is_string()) {
        error = "invalid glyph mapping: " + name;
        return std::nullopt;
      }
      const auto color = entry.value("color", std::string("foreground"));
      if (color != "foreground" && color != "original") {
        error = "invalid color mode for " + name;
        return std::nullopt;
      }
      std::filesystem::path file(FileUtils::expandUserPath(entry.at("file").get<std::string>()));
      if (file.extension() != ".svg" && file.extension() != ".SVG") {
        error = "glyph file must be SVG: " + name;
        return std::nullopt;
      }
      if (file.is_relative()) {
        file = path.parent_path() / file;
      }
      // Missing files use the normal glyph. A later reload can pick up a file
      // added while the shell is running; malformed SVGs fall back at decode.
      std::error_code ec;
      if (!std::filesystem::is_regular_file(file, ec)) {
        kLog.warn("missing SVG for '{}': {}", name, file.string());
        continue;
      }
      pack.m_assets.emplace(name, Asset{file.lexically_normal().string(), color == "foreground"});
    }
    return pack;
  } catch (const std::exception& e) {
    error = e.what();
    return std::nullopt;
  }
}

std::optional<GlyphTheme::Asset> GlyphTheme::Pack::resolve(std::string_view name) const {
  if (name.empty() || codepointLiteral(name)) {
    return std::nullopt;
  }
  if (auto it = m_assets.find(std::string(name)); it != m_assets.end()) {
    return it->second;
  }
  // An exact semantic mapping wins over its underlying Tabler alias.
  const auto& aliases = GlyphRegistry::aliases();
  if (auto alias = aliases.find(std::string(name)); alias != aliases.end()) {
    if (auto it = m_assets.find(std::string(alias->second)); it != m_assets.end()) {
      return it->second;
    }
  }
  return std::nullopt;
}

void GlyphTheme::Pack::invalidateTextures(AsyncTextureCache& cache) const {
  // Aliases often share a file. Advance each file's generation once per reload,
  // before any controls request it, so all glyphs and shadows share one decode.
  std::unordered_set<std::string> paths;
  for (const auto& [name, asset] : m_assets) {
    if (paths.insert(asset.path).second) {
      cache.invalidatePath(asset.path);
    }
  }
}

void GlyphTheme::configure(const std::string& manifest, AsyncTextureCache* cache) {
  Pack next;
  if (!manifest.empty()) {
    std::string error;
    if (auto loaded = Pack::load(manifest, error)) {
      next = std::move(*loaded);
    } else {
      kLog.warn("could not load '{}': {}; using font glyphs", manifest, error);
    }
  }
  g_pack = std::move(next);
  if (cache != nullptr) {
    g_pack.invalidateTextures(*cache);
  }
  changed().emit();
}

std::optional<GlyphTheme::Asset> GlyphTheme::resolve(std::string_view name) { return g_pack.resolve(name); }
Signal<>& GlyphTheme::changed() {
  static Signal<> signal;
  return signal;
}
