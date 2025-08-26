#pragma once

// src includes
#include "SimpleProfiler.h"

// lib includes
#include <SDL3/SDL.h>

// std includes
#include <atomic>
#include <cstdint>
#include <unordered_map>
#include <vector>

// forward declarations
class ThreadPool;
struct Timer;


// Wrapper class for the SDL_Renderer
class DotRenderer {
public:
    // Constructor and destructor

    DotRenderer(SDL_Window *window, ThreadPool *threadPool, Timer &timer);
    ~DotRenderer();

    // Gets a reference to the SDL_Renderer
    SDL_Renderer *GetSDLRenderer() const { return m_sdlRenderer; }

public:
    /*
    Wrapper function for SDL_SetRenderDrawColor

    @param r The red channel
    @param g The green channel
    @param b The blue channel
    @param a The alpha channel
    */
    void SetDrawColor(Uint8 r, Uint8 g, Uint8 b, Uint8 a);
    // Wrapper function for SDL_RenderClear
    void Clear();
    // Wrapper function for SDL_RenderPresent
    void Present();

public:
    /*
    Draws a filled rectangle at with given minimum and max positions

    @param mx The minimum x position
    @param my The minimum y position
    @param Mx The maximum x position
    @param My The maximum y position
    */
    void DrawRect(float mx, float my, float Mx, float My);
    /*
    Wrapper function for SDL_RenderTexture

    @param texture A pointer to the texture to render
    @param srcRect The source size of the texture
    @param dstRect The destination size and position of the texture
    */
    void RenderTexture(SDL_Texture *texture, const SDL_FRect *srcRect,
                     const SDL_FRect *dstRect);
    /*
    Draws multiple circles using thread pool and SIMD operations.

    @param pos_x Array of x positions
    @param pos_y Array of y positions
    @param radii Array of radii
    @param aliveIndices A vector of indices from the currently alive dots
    @param timer The timer to benchmark performance with
    */
    void BatchDrawCirclesCPU_threaded(float pos_x[], float pos_y[],
                                   uint8_t radii[],
                                   std::vector<size_t> aliveIndices,
                                   Timer& timer);

    void updateTime(float deltaTime);

private:
    // circle span and struct definitions

    struct CircleSpan
    {
        int y_offset;
        int x_start_offset;
        int length;
    };
    struct CirclePixels
    {
        std::vector<CircleSpan> spans;
    };
    
    // cached circles to speed up render loop
    std::unordered_map<int, CirclePixels> circleCache;

    /*
    Creates a circle of a given radius and fills the circle cache with the generated circle
    */
    void CreateCircle(int radius);

public:
    /*
    Blends a given color into the range of a pixel color buffer.

    @param color A uint32_t color to blend with
    @param dst_buffer A pointer to a buffer to blend in
    @param size The amount of pixels to blend
    */
    void BlendSolidColorsSIMD(uint32_t color, uint32_t* dst_buffer, size_t size);
    
    /**
    Blends two colors together via saturated addition.

    @param a A uint32_t color
    @param b A uint32_t color
    @returns A uint32_t blended color
    */
    uint32_t BlendSolidColors(uint32_t a, uint32_t b);

private:
    // pixel buffers to use, minimizes sdl render calls

    uint32_t *m_pixelBuffer;
    const size_t bufferSize;

    SDL_Texture *frameTexture;

    float m_totalTime = 0.f;

private:
    /*
    Draws a point via the SDL_Renderer

    @param x The x coordinate of the pixel
    @param y The y coordinate of the pixel
    */
    void DrawPoint(int x, int y);

    // delete copy and copy assignment operators

    DotRenderer(const DotRenderer &) = delete;
    DotRenderer &operator=(const DotRenderer &) = delete;

private:
    // External References

    SDL_Renderer *m_sdlRenderer;
    ThreadPool *m_threadPool;
    Timer &m_timer;
};
