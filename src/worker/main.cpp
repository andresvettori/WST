#include <SDL.h>

#include <array>
#include <cstdint>
#include <cstdio>

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 200;

std::uint32_t color(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return (0xffu << 24u) | (std::uint32_t(r) << 16u) |
           (std::uint32_t(g) << 8u) | std::uint32_t(b);
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1) {
        std::printf("worker target: %s\n", argv[1]);
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "WST Worker",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        960,
        600,
        SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Renderer* renderer =
        SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_Texture* texture = SDL_CreateTexture(
        renderer,
        SDL_PIXELFORMAT_RGBA8888,
        SDL_TEXTUREACCESS_STREAMING,
        kWidth,
        kHeight);
    if (!texture) {
        std::fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    std::array<std::uint32_t, kWidth * kHeight> pixels{};

    bool running = true;
    while (running) {
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT ||
                (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE)) {
                running = false;
            }
        }

        static std::uint32_t frame = 0;
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const int band = (x + y + static_cast<int>(frame)) / 16;
                pixels[static_cast<std::size_t>(y * kWidth + x)] =
                    color(static_cast<std::uint8_t>((band * 17) & 0xff),
                          static_cast<std::uint8_t>((y * 255) / kHeight),
                          static_cast<std::uint8_t>((x * 255) / kWidth));
            }
        }
        ++frame;

        SDL_UpdateTexture(texture, nullptr, pixels.data(),
                          kWidth * static_cast<int>(sizeof(std::uint32_t)));
        SDL_RenderClear(renderer);

        SDL_Rect destination{};
        int windowWidth = 0;
        int windowHeight = 0;
        SDL_GetWindowSize(window, &windowWidth, &windowHeight);
        const float sourceAspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
        const float windowAspect =
            windowHeight > 0 ? static_cast<float>(windowWidth) / static_cast<float>(windowHeight) : sourceAspect;
        if (windowAspect > sourceAspect) {
            destination.h = windowHeight;
            destination.w = static_cast<int>(destination.h * sourceAspect);
        } else {
            destination.w = windowWidth;
            destination.h = static_cast<int>(destination.w / sourceAspect);
        }
        destination.x = (windowWidth - destination.w) / 2;
        destination.y = (windowHeight - destination.h) / 2;
        SDL_RenderCopy(renderer, texture, nullptr, &destination);
        SDL_RenderPresent(renderer);
    }

    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
