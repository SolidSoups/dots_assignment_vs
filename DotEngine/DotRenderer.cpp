#include "DotRenderer.h"

#include "Dots.h"
#include "Settings.h"
#include "SimpleProfiler.h"
#include "ThreadPool.h"

// lib
#include <SDL3/SDL.h>
#include <SDL3/SDL_render.h>

// std
#include <immintrin.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <thread>

DotRenderer::DotRenderer(
    SDL_Window *window, ThreadPool *threadPool, Timer &timer)
    : m_sdlRenderer(nullptr), m_threadPool(threadPool), m_timer(timer),
    bufferSize(Settings::SCREEN_WIDTH * Settings::SCREEN_HEIGHT),
    m_totalTime(0.f)
{
    m_sdlRenderer = SDL_CreateRenderer(window, nullptr);
    if (!m_sdlRenderer)
        return;

    // init frame texture and pixel buffer
    m_pixelBuffer = new (std::nothrow) uint32_t[bufferSize];
    frameTexture = SDL_CreateTexture(m_sdlRenderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        Settings::SCREEN_WIDTH,
        Settings::SCREEN_HEIGHT);

    // initialize circle cache
    for (int r = Dots::RADIUS; r <= Dots::RADIUS + 3; ++r)
    {
        CreateCircle(r);
    }
}

// may be naive circle function, but it's never used in the game loop
void DotRenderer::CreateCircle(int radius)
{
    CirclePixels newCircle;
    for (int y = -radius; y <= radius; y++)
    {
        for (int x = -radius; x <= radius; x++)
        {
            if ((x * x + y * y) <= radius * radius)
            {  // inside the circle
                int startX = x;
                while ((x * x) + (y * y) <= radius * radius)
                {
                    x++;
                }
                newCircle.spans.push_back({ y, startX, x - startX });
            }
        }
    }
    circleCache[radius] = newCircle;
}

DotRenderer::~DotRenderer()
{
    delete[] m_pixelBuffer;

    if (m_sdlRenderer)
    {
        SDL_DestroyTexture(frameTexture);

        SDL_DestroyRenderer(m_sdlRenderer);
        m_sdlRenderer = nullptr;
    }
}

void DotRenderer::SetDrawColor(Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    if (m_sdlRenderer)
    {
        SDL_SetRenderDrawColor(m_sdlRenderer, r, g, b, a);
    }
}

void DotRenderer::Clear()
{
    if (m_sdlRenderer)
    {
        SDL_RenderClear(m_sdlRenderer);
    }
}

void DotRenderer::Present()
{
    if (m_sdlRenderer)
    {
        SDL_RenderPresent(m_sdlRenderer);
    }
}

void DotRenderer::DrawPoint(int x, int y)
{
    if (m_sdlRenderer)
    {
        SDL_RenderPoint(m_sdlRenderer, x, y);
    }
}

void DotRenderer::updateTime(float deltaTime)
{
    m_totalTime += deltaTime;
}

void DotRenderer::BatchDrawCirclesCPU_threaded(float pos_x[],
    float pos_y[],
    uint8_t radii[],
    std::vector<size_t> aliveIndices,
    Timer &timer)
{
    Timer &t_total = timer.startChild("batch_rendering");
    size_t size = aliveIndices.size();

    if (!m_sdlRenderer || size == 0)
        return;

    // clear the buffer for the new frame
    memset(m_pixelBuffer, 0, bufferSize * sizeof(uint32_t));

    const int nThreads = m_threadPool->num_threads;
    const int rowsPerThread = Settings::SCREEN_HEIGHT / nThreads;

    // start benchmarks
    auto &t_drawing = t_total.startChild("drawing_and_blending");
    auto &t_queueing = t_drawing.startChild("queuing_jobs");

    // queue threads with jobs
    for (int t = 0; t < nThreads; ++t)
    {
        // divide screen height into regions
        const int startY = t * rowsPerThread;
        const int endY = (t == nThreads - 1) ? Settings::SCREEN_HEIGHT
                                             : startY + rowsPerThread;

        // queue a thread
        m_threadPool->queueJob(
            [this, &aliveIndices, pos_x, pos_y, radii, size, startY, endY]()
            {
                // for each dot index in this region
                for (size_t di = 0; di < size; ++di)
                {
                    size_t index = aliveIndices[di];

                    // get properties of the dot
                    const int centerX = static_cast<int>(pos_x[index]);
                    const int centerY = static_cast<int>(pos_y[index]);
                    const int radius = radii[index];

                    // skip dot if it's outside the region
                    if (centerY + radius < startY || centerY - radius >= endY)
                        continue;

                    // find the precomputed circle pixels
                    auto it = circleCache.find(radius);
                    if (it == circleCache.end())
                        continue;

                    // NEW COLOR CALCULATION
                    uint8_t red = static_cast<uint8_t>(
                        (std::cos((m_totalTime + pos_x[index]) * 0.1f) * 0.5f + 0.5f) * 255.f
                    );
                    uint8_t green = static_cast<uint8_t>(
                        (std::cos((m_totalTime + pos_y[index]) * 0.9f) * 0.5f + 0.5f) * 255.f
                    );
                    uint8_t blue = static_cast<uint8_t>(
                        (std::cos(m_totalTime * 0.4f) * 0.5f + 0.5f) * 255.f
                    );
                    // ARGB color Format
                    uint32_t color = (255 << 24) | (red << 16) | (green << 8) | blue;

                    // the precalculated circle struct is divided into spans for each y offset
                    // loop through each span of the precomputed circle
                    for (const auto &span : it->second.spans)
                    {
                        int pixelY = centerY + span.y_offset;

                        // draw pixel span ONLY if it falls within this region
                        if (pixelY >= startY && pixelY < endY)
                        {
                            int startX = centerX + span.x_start_offset;
                            int endX = startX + span.length;

                            // clamp span to screen
                            int clampedStartX = std::max(0, startX);
                            int clampedEndX = std::min(
                                Settings::SCREEN_WIDTH, endX);
                            int clampedLength = clampedEndX - clampedStartX;

                            if (clampedLength > 0)
                            {
                                size_t pixelIndex = clampedStartX + pixelY * Settings::SCREEN_WIDTH;

                                // blend the current pixel from the combined buffer ...
                                // ... with the new pixel we just calculated
                                BlendSolidColorsSIMD(
                                    color, 
                                    m_pixelBuffer + pixelIndex,
                                    clampedLength
                                );
                            }
                        }
                    }
                }
            });
    }
    t_queueing.stopClock();

    // wait for all workers to finish their jobs (+benchmarking)
    auto &t_wait = t_drawing.startChild("wait_for_threads");
    
    m_threadPool->wait();
    
    t_wait.stopClock();
    t_drawing.stopClock();

    // update and render texture
    auto &t_sdlCalls = t_total.startChild("sdl_calls");
    
    SDL_UpdateTexture(frameTexture,
        nullptr,
        m_pixelBuffer,
        Settings::SCREEN_WIDTH * sizeof(uint32_t));
    SDL_RenderTexture(m_sdlRenderer, frameTexture, nullptr, nullptr);

    t_sdlCalls.stopClock();
    t_total.stopClock();
}

void DotRenderer::BlendSolidColorsSIMD(
    uint32_t color, uint32_t *dst_buffer, size_t size)
{
    // broadcast the uint32_t color in all four 32 bit lanes of a 128-bit register
    __m128i src_pixels = _mm_set1_epi32(color);

    size_t i = 0;
    for (; i + 3 < size; i += 4)
    {
        // load 128 bits from the dst buffer at the index i
        __m128i dst_pixels = _mm_loadu_si128((__m128i *)(dst_buffer + i));

        // add each channel with saturation. The '_epu8' interprets the 128-bit register
        // as having 32 lanes, each 8 bits, and will add each lane with eachother. We have 
        // 4 pixels in these registers, and each pixel has 4 channels for alpha, red, green and blue. 
        // so this operation will add each channel with eachother.
        __m128i result = _mm_adds_epu8(src_pixels, dst_pixels);
        _mm_storeu_si128((__m128i *)(dst_buffer + i), result);
    }

    // clean up remaining indexes
    for (; i < size; ++i)
    {
        dst_buffer[i] = BlendSolidColors(color, dst_buffer[i]);
    }
}

// no support for alpha
uint32_t DotRenderer::BlendSolidColors(uint32_t src, uint32_t dst)
{
    // extract rgb
    uint32_t srcR = (src >> 16) & 0xFF;
    uint32_t srcG = (src >> 8) & 0xFF;
    uint32_t srcB = src & 0xFF;

    uint32_t dstR = (dst >> 16) & 0xFF;
    uint32_t dstG = (dst >> 8) & 0xFF;
    uint32_t dstB = dst & 0xFF;

    // add with saturation
    uint32_t r = std::min(255U, srcR + dstR);
    uint32_t g = std::min(255U, srcG + dstG);
    uint32_t b = std::min(255U, srcB + dstB);

    return 0xFF000000 | (r << 16) | (g << 8) | b;  // Full alpha
}

void DotRenderer::DrawRect(float minX, float minY, float maxX, float maxY)
{
    if (!m_sdlRenderer)
        return;

    SDL_FRect dst{ minX, minY, maxX, maxY };
    SDL_RenderFillRect(m_sdlRenderer, &dst);
}

void DotRenderer::RenderTexture(
    SDL_Texture *texture, const SDL_FRect *srcRect, const SDL_FRect *dstRect)
{
    if (m_sdlRenderer && texture)
    {
        SDL_RenderTexture(m_sdlRenderer, texture, srcRect, dstRect);
    }
}
