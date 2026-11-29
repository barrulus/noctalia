#include "render/codecs/codecs.h"
#include "render/core/async_texture_cache.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/glyph_node.h"
#include "render/scene/image_node.h"
#include "render/text/glyph_registry.h"
#include "tests/test_check.h"
#include "ui/controls/glyph.h"
#include "ui/controls/image.h"
#include "ui/glyph_theme.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
  std::uint32_t nextTexture = 0;
  std::map<std::uint32_t, std::vector<std::uint8_t>> pixels;
  class TestTextures final : public TextureManager {
  public:
    TextureHandle loadFromRgba(const std::uint8_t* p, int w, int h, bool) override {
      const auto id = ++nextTexture;
      pixels[id] = std::vector<std::uint8_t>(p, p + w * h * 4);
      return {.id = TextureId{id}, .width = w, .height = h, .sourceWidth = w, .sourceHeight = h};
    }
    TextureHandle loadFromRaw(const std::uint8_t*, std::size_t, int, int, int, PixmapFormat, bool) override {
      return {};
    }
    TextureHandle loadFromPixels(const std::uint8_t*, int, int, TextureDataFormat, TextureFilter, bool) override {
      return {};
    }
    TextureHandle createEmpty(int, int, TextureDataFormat, TextureFilter) override { return {}; }
    bool replace(TextureHandle&, const std::uint8_t*, int, int, TextureDataFormat, TextureFilter, bool) override {
      return false;
    }
    bool updateSubImage(TextureHandle&, const std::uint8_t*, int, int, int, int, TextureDataFormat) override {
      return false;
    }
    void unload(TextureHandle& handle) override {
      pixels.erase(handle.id.value());
      handle = {};
    }
    void cleanup() override {}
    void abandonGpuResources() noexcept override { pixels.clear(); }
    void probeExtensions() override {}
  };

  class TestRenderer final : public Renderer {
  public:
    AsyncTextureCache* cache = nullptr;
    AsyncTextureCache* asyncTextureCache() noexcept override { return cache; }
    float scale = 1;
    TestTextures textures;
    TextMetrics
    measureText(std::string_view, float f, const TextFont&, float, int, TextAlign, TextEllipsize, bool) override {
      return {.width = f, .bottom = f};
    }
    TextMetrics measureFont(float f, const TextFont&) override { return {.bottom = f}; }
    void measureTextCursorStops(
        std::string_view, float, const std::vector<std::size_t>&, std::vector<float>&, const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view, float, const std::vector<std::size_t>&, float, std::vector<TextCursorStop>&, const TextFont&
    ) override {}
    TextMetrics measureGlyph(char32_t, float f) override { return {.width = f, .top = -f * .75F, .bottom = f * .25F}; }
    TextureManager& textureManager() override { return textures; }
    float renderScale() const noexcept override { return scale; }
  };

  void write(const std::filesystem::path& path, const std::string& content) { std::ofstream(path) << content; }
  std::string svg(const std::string& color) {
    return R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><rect width="16" height="16" fill=")svg"
        + color
        + R"svg("/></svg>)svg";
  }
  GlyphNode& font(Glyph& g) { return *static_cast<GlyphNode*>(g.children().front().get()); }
  Image& image(Glyph& g) { return *static_cast<Image*>(g.children().back().get()); }
  ImageNode& imageNode(Glyph& g) { return *static_cast<ImageNode*>(image(g).children().front().get()); }
  void dispatch(AsyncTextureCache& cache, int timeout = 10) {
    std::vector<pollfd> fds;
    cache.addPollFds(fds);
    ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeout);
    cache.dispatch(fds, 0);
  }
  void ready(Glyph& g, TestRenderer& renderer, AsyncTextureCache& cache) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
      g.measure(renderer);
      dispatch(cache);
    } while (font(g).visible() && std::chrono::steady_clock::now() < deadline);
    TEST_CHECK(!font(g).visible());
    TEST_CHECK(image(g).visible());
  }
} // namespace

std::unique_ptr<TextureManager> createDefaultTextureManager() { return std::make_unique<TestTextures>(); }

int main() {
  char temp[] = "/tmp/noctalia-glyph-pack-XXXXXX";
  TEST_CHECK(mkdtemp(temp) != nullptr);
  const std::filesystem::path dir(temp), manifest = dir / "pack.json";
  write(dir / "a.svg", svg("red"));
  write(dir / "b.svg", svg("blue"));
  write(dir / "bad.svg", "not an SVG");
  nlohmann::json data = {
      {"version", 1},
      {"glyphs",
       {{"volume", {{"file", "a.svg"}}},
        {"volume-mute", {{"file", "b.svg"}, {"color", "original"}}},
        {"volume-x", {{"file", "a.svg"}}},
        {"volume-zero", {{"file", "b.svg"}}},
        {"media-play", {{"file", "bad.svg"}}},
        {"media-pause", {{"file", "missing.svg"}}}}}
  };
  write(manifest, data.dump());
  std::string error;
  auto pack = GlyphTheme::Pack::load(manifest.string(), error);
  TEST_CHECK(pack.has_value());
  TEST_CHECK(error.empty());
  TEST_CHECK(pack->resolve("volume-high")->path == (dir / "a.svg").string());
  TEST_CHECK(!pack->resolve("volume-mute")->foreground);
  TEST_CHECK(!pack->resolve("media-pause"));
  TEST_CHECK(!pack->resolve("unmapped"));
  TEST_CHECK(!pack->resolve("U+F123"));
  auto invalid = data;
  invalid["version"] = 2;
  write(manifest, invalid.dump());
  TEST_CHECK(!GlyphTheme::Pack::load(manifest.string(), error));
  invalid = data;
  invalid["glyphs"]["volume"]["color"] = "invalid";
  write(manifest, invalid.dump());
  TEST_CHECK(!GlyphTheme::Pack::load(manifest.string(), error));
  invalid = data;
  invalid["glyphs"]["volume"]["file"] = "a.png";
  write(manifest, invalid.dump());
  TEST_CHECK(!GlyphTheme::Pack::load(manifest.string(), error));
  write(manifest, "{");
  TEST_CHECK(!GlyphTheme::Pack::load(manifest.string(), error));
  write(manifest, data.dump());

  codecs::installImageDecoder();
  AsyncTextureCache cache;
  TestRenderer renderer;
  renderer.cache = &cache;
  {
    Glyph g;
    g.setGlyphSize(16);
    g.setGlyph("volume-high");
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    TEST_NEAR(g.width(), 16, .01);
    const auto baseline = g.baselineOffset();
    GlyphTheme::configure(manifest.string(), &cache);
    ready(g, renderer, cache);
    const auto first = image(g).textureId();
    TEST_CHECK(pixels[first.value()][0] == 255);
    TEST_CHECK(imageNode(g).alphaMaskTint());
    TEST_NEAR(g.baselineOffset(), baseline, .01);
    const Color foreground{.2F, .4F, .6F, 1};
    g.setColor(foreground);
    TEST_CHECK(imageNode(g).tint() == foreground);
    Glyph second;
    second.setGlyphSize(16);
    second.setGlyph("volume-high");
    ready(second, renderer, cache);
    TEST_CHECK(image(second).textureId() == first);
    const auto uploads = nextTexture;
    for (int i = 0; i < 20; ++i) {
      g.measure(renderer);
      second.measure(renderer);
    }
    TEST_CHECK(nextTexture == uploads);

    g.setGlyph("volume-mute");
    TEST_CHECK(font(g).visible());
    ready(g, renderer, cache);
    TEST_CHECK(pixels[image(g).textureId().value()][2] == 255);
    TEST_CHECK(!imageNode(g).alphaMaskTint());
    TEST_CHECK(font(g).codepoint() == GlyphRegistry::lookup("volume-mute"));
    // These aliases share a font codepoint, but their SVG overrides differ.
    g.setGlyph("volume-x");
    ready(g, renderer, cache);
    TEST_CHECK(pixels[image(g).textureId().value()][0] == 255);
    g.setGlyph("volume-zero");
    ready(g, renderer, cache);
    TEST_CHECK(pixels[image(g).textureId().value()][2] == 255);
    // A direct codepoint must leave the named pack even when the character is unchanged.
    g.setCodepoint(font(g).codepoint());
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    TEST_CHECK(!image(g).visible());
    g.setGlyph("volume-high");
    ready(g, renderer, cache);
    renderer.scale = 1.5F;
    ready(g, renderer, cache);
    TEST_CHECK(image(g).sourceWidth() == 24);
    TEST_NEAR(g.width(), 16, .01);
    g.setShadow(Color{0, 0, 0, .5F}, 1, 2);
    g.measure(renderer);
    auto* shadow = static_cast<Image*>(g.children()[1].get());
    TEST_CHECK(shadow->visible());
    TEST_CHECK(shadow->textureId() == image(g).textureId());
    g.clearShadow();
    TEST_CHECK(!shadow->visible());

    // Reload the same path with different bytes. Advance its generation once, even with aliases.
    write(dir / "a.svg", svg("lime"));
    const auto oldGeneration = cache.generation((dir / "a.svg").string());
    GlyphTheme::configure(manifest.string(), &cache);
    TEST_CHECK(cache.generation((dir / "a.svg").string()) == oldGeneration + 1);
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    TEST_CHECK(!image(g).visible());
    ready(g, renderer, cache);
    TEST_CHECK(pixels[image(g).textureId().value()][1] == 255);
    TEST_CHECK(pixels[image(g).textureId().value()][0] == 0);
    ready(second, renderer, cache);
    TEST_CHECK(image(second).textureId() == image(g).textureId());

    // A broken replacement at the same path must hide the retiring texture.
    write(dir / "a.svg", "broken replacement SVG");
    GlyphTheme::configure(manifest.string(), &cache);
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    TEST_CHECK(!image(g).visible());
    const auto failureDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (image(g).loadState() == ImageLoadState::Loading && std::chrono::steady_clock::now() < failureDeadline) {
      dispatch(cache);
    }
    TEST_CHECK(image(g).loadState() == ImageLoadState::Failed);
    TEST_CHECK(font(g).visible());
    TEST_CHECK(!image(g).visible());
    write(dir / "a.svg", svg("lime"));
    GlyphTheme::configure(manifest.string(), &cache);
    ready(g, renderer, cache);
    TEST_CHECK(pixels[image(g).textureId().value()][1] == 255);

    // A rapid state change must never present the previous state's async completion.
    GlyphTheme::configure(manifest.string(), &cache);
    g.setGlyph("volume-high");
    g.measure(renderer);
    g.setGlyph("volume-mute");
    ready(g, renderer, cache);
    TEST_CHECK(pixels[image(g).textureId().value()][2] == 255);
    g.setGlyph("media-play");
    g.measure(renderer);
    for (int i = 0; i < 10; ++i) {
      dispatch(cache);
    }
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    TEST_CHECK(!image(g).visible());
    g.setGlyph("media-pause");
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    g.setGlyph("unmapped");
    g.measure(renderer);
    TEST_CHECK(font(g).visible());

    g.setGlyph("volume-high");
    ready(g, renderer, cache);
    cache.abandonGpuResources();
    g.invalidateGpuResources(renderer, 2);
    second.invalidateGpuResources(renderer, 2);
    cache.reloadResidentTextures();
    ready(g, renderer, cache);
    TEST_CHECK(pixels.contains(image(g).textureId().value()));
    GlyphTheme::configure("", &cache);
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    TEST_CHECK(!image(g).visible());
    GlyphTheme::configure((dir / "absent.json").string(), &cache);
    g.measure(renderer);
    TEST_CHECK(font(g).visible());
    g.suppress();
    GlyphTheme::configure(manifest.string(), &cache);
    g.measure(renderer);
    TEST_CHECK(!g.visible());
    TEST_NEAR(g.width(), 0, .01);
    GlyphTheme::configure("", nullptr);
  }
  cache.trimUnused();
  std::filesystem::remove_all(dir);
  return 0;
}
