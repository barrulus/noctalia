#include "ui/controls/glyph.h"

#include "render/core/renderer.h"
#include "render/scene/glyph_node.h"
#include "render/text/glyph_registry.h"
#include "ui/controls/image.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <memory>

Glyph::Glyph() {
  auto glyph = std::make_unique<GlyphNode>();
  m_glyphNode = static_cast<GlyphNode*>(addChild(std::move(glyph)));
  m_logicalFontSize = Style::fontSizeBody;
  m_glyphNode->setFontSize(m_logicalFontSize);
  applyPalette();
  m_paletteConn = paletteChanged().connect([this] { applyPalette(); });
  m_packConn = GlyphTheme::changed().connect([this] { refreshPack(); });
}

bool Glyph::setGlyph(std::string_view name) {
  if (m_name == name && !m_name.empty()) {
    return false;
  }
  m_name = name;
  m_glyphNode->setCodepoint(GlyphRegistry::lookup(name));
  refreshPack();
  return true;
}

bool Glyph::setCodepoint(char32_t codepoint) {
  if (m_name.empty() && codepoint == m_glyphNode->codepoint()) {
    return false;
  }
  m_name.clear();
  m_glyphNode->setCodepoint(codepoint);
  refreshPack();
  return true;
}

void Glyph::refreshPack() {
  m_asset = GlyphTheme::resolve(m_name);
  m_svgRequestActive = false;
  syncSvgVisibility();
  applyPalette();
  m_measureCached = false;
  markLayoutDirty();
}

void Glyph::syncSvgVisibility() {
  // Image may retain an old texture while a new generation or size loads.
  // Only show the SVG once the current request is ready.
  const bool ready = m_svgRequestActive && m_svg != nullptr && m_svg->loadState() == ImageLoadState::Ready;
  m_glyphNode->setVisible(!ready);
  if (m_svg != nullptr) {
    m_svg->setVisible(ready);
  }
  if (m_svgShadow != nullptr) {
    m_svgShadow->setVisible(ready && m_shadowColor.has_value() && m_svgShadow->loadState() == ImageLoadState::Ready);
  }
}

void Glyph::syncSvg(Renderer& renderer) {
  auto* cache = renderer.asyncTextureCache();
  if (!m_asset || cache == nullptr) {
    m_svgRequestActive = false;
    if (m_svg != nullptr) {
      m_svg->clear(renderer);
    }
    if (m_svgShadow != nullptr) {
      m_svgShadow->clear(renderer);
    }
    syncSvgVisibility();
    return;
  }
  if (m_svg == nullptr) {
    auto shadow = std::make_unique<Image>();
    m_svgShadow = static_cast<Image*>(addChild(std::move(shadow)));
    m_svgShadow->setParticipatesInLayout(false);
    m_svgShadow->setAsyncReadyCallback([this] { syncSvgVisibility(); });
    auto image = std::make_unique<Image>();
    m_svg = static_cast<Image*>(addChild(std::move(image)));
    m_svg->setParticipatesInLayout(false);
    m_svg->setFit(ImageFit::Contain);
    m_svg->setAsyncReadyCallback([this] { syncSvgVisibility(); });
    applyPalette();
  }
  const int size = std::max(1, static_cast<int>(std::ceil(std::max(width(), height()))));
  m_svg->setPosition(0, 0);
  m_svg->setSize(width(), height());
  m_svgRequestActive = true;
  m_svg->setSourceFile(renderer, m_asset->path, {.targetSize = size});
  if (m_shadowColor) {
    m_svgShadow->setPosition(m_shadowOffsetX, m_shadowOffsetY);
    m_svgShadow->setSize(width(), height());
    m_svgShadow->setSourceFile(renderer, m_asset->path, {.targetSize = size});
  } else {
    m_svgShadow->clear(renderer);
  }
  syncSvgVisibility();
}

void Glyph::doInvalidateGpuResources(Renderer&) {
  m_svgRequestActive = false;
  syncSvgVisibility();
  m_measureCached = false;
}

void Glyph::setGlyphSize(float size) {
  if (size == m_logicalFontSize) {
    return;
  }
  m_logicalFontSize = size;
  m_glyphNode->setFontSize(size);
  m_measureCached = false;
}

void Glyph::setColor(const ColorSpec& color) {
  m_color = color;
  applyPalette();
}

void Glyph::setColor(const Color& color) { setColor(fixedColorSpec(color)); }

void Glyph::setShadow(const ColorSpec& color, float offsetX, float offsetY) {
  m_shadowColor = color;
  m_shadowOffsetX = offsetX;
  m_shadowOffsetY = offsetY;
  applyPalette();
}

void Glyph::setShadow(const Color& color, float offsetX, float offsetY) {
  setShadow(fixedColorSpec(color), offsetX, offsetY);
}

void Glyph::clearShadow() {
  m_shadowColor.reset();
  m_glyphNode->clearShadow();
  syncSvgVisibility();
  markLayoutDirty();
}

void Glyph::applyPalette() {
  m_glyphNode->setColor(resolveColorSpec(m_color));
  if (m_svg != nullptr) {
    m_svg->setForegroundTint(m_asset && m_asset->foreground ? std::optional<ColorSpec>{m_color} : std::nullopt);
    m_svgShadow->setForegroundTint(m_shadowColor);
  }
  if (m_shadowColor.has_value()) {
    m_glyphNode->setShadow(resolveColorSpec(*m_shadowColor), m_shadowOffsetX, m_shadowOffsetY);
  }
}

void Glyph::doLayout(Renderer& renderer) { measure(renderer); }

LayoutSize Glyph::doMeasure(Renderer& renderer, const LayoutConstraints& constraints) {
  return measureWithConstraints(renderer, constraints);
}

void Glyph::doArrange(Renderer& renderer, const LayoutRect& rect) {
  setPosition(rect.x, rect.y);
  LayoutConstraints constraints;
  constraints.setExactWidth(rect.width);
  if (rect.height > 0.0F) {
    constraints.setExactHeight(rect.height);
  }
  measureWithConstraints(renderer, constraints);
}

void Glyph::suppress() {
  m_suppressed = true;
  setVisible(false);
  setParticipatesInLayout(false);
  Node::setSize(0.0F, 0.0F);
}

void Glyph::measure(Renderer& renderer) {
  LayoutConstraints constraints;
  if (width() > 0.0F && !sizeAssignedByLayout()) {
    constraints.setExactWidth(width());
  }
  measureWithConstraints(renderer, constraints);
}

LayoutSize Glyph::measureWithConstraints(Renderer& renderer, const LayoutConstraints& constraints) {
  if (m_suppressed) {
    Node::setSize(0.0F, 0.0F);
    return LayoutSize{.width = 0.0F, .height = 0.0F};
  }
  const float renderScale = renderer.renderScale();
  if (m_measureCached
      && m_cachedCodepoint == m_glyphNode->codepoint()
      && m_cachedFontSize == m_glyphNode->fontSize()
      && m_cachedLogicalFontSize == m_logicalFontSize
      && m_cachedConstraintMaxWidth == constraints.maxWidth
      && m_cachedConstraintMaxHeight == constraints.maxHeight
      && m_cachedRenderScale == renderScale
      && m_cachedHasConstraintMaxWidth == constraints.hasMaxWidth
      && m_cachedHasConstraintMaxHeight == constraints.hasMaxHeight) {
    syncSvg(renderer);
    return LayoutSize{.width = width(), .height = height()};
  }
  auto metrics = renderer.measureGlyph(m_glyphNode->codepoint(), m_glyphNode->fontSize());

  // Tabler icons are designed on a square viewport. Keep layout stable by
  // exposing that square instead of each icon's ink box; only the internal
  // glyph origin uses measured ink extents for centering.
  const float boxSize = std::round(m_logicalFontSize);
  const float finalWidth = constraints.hasExactWidth() ? constraints.maxWidth : boxSize;
  const float finalHeight = constraints.hasExactHeight() ? constraints.maxHeight : boxSize;
  Node::setSize(std::round(finalWidth), std::round(finalHeight));

  const float glyphCenterX = (metrics.left + metrics.right) * 0.5F;
  const float glyphInkCenter = (metrics.top + metrics.bottom) * 0.5F; // relative to baseline
  m_baselineOffset = height() * 0.5F - glyphInkCenter;
  m_glyphNode->setPosition(width() * 0.5F - glyphCenterX, m_baselineOffset);

  m_cachedCodepoint = m_glyphNode->codepoint();
  m_cachedFontSize = m_glyphNode->fontSize();
  m_cachedLogicalFontSize = m_logicalFontSize;
  m_cachedConstraintMaxWidth = constraints.maxWidth;
  m_cachedConstraintMaxHeight = constraints.maxHeight;
  m_cachedRenderScale = renderScale;
  m_cachedHasConstraintMaxWidth = constraints.hasMaxWidth;
  m_cachedHasConstraintMaxHeight = constraints.hasMaxHeight;
  m_measureCached = true;
  syncSvg(renderer);
  return LayoutSize{.width = width(), .height = height()};
}
