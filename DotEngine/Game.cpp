#include "Game.h"
#include "Debug.h"
#include "DotRenderer.h"
#include "SimpleProfiler.h"
#include "ThreadPool.h"
#include <cstdlib>
#include <mutex>
#include <immintrin.h>

Game::Game(DotRenderer *aRenderer, ThreadPool *threadPool, Timer &timer)
    : renderer(aRenderer), threadPool(threadPool), timer(timer),
      dots_mutexes(Dots::MAX_DOTS) {
  dots.init();

  // Color settings for debug
  KeySettings settings;
  settings.textColor = {100, 255, 100, 255};
  Debug::UpdateKeySettings("Grid_Build", settings);
  Debug::UpdateKeySettings("Dots_Update", settings);
  Debug::UpdateKeySettings("Dots_Collision", settings);
  Debug::UpdateKeySettings("Dots_Render", settings);

  grid.rebuild(dots);
}

Game::~Game() {}

void Game::Update(float aDeltaTime) {
  auto &t_total = timer.startChild("update_total");

  // cull dots first
  cullDots(t_total);

  auto &t_rebuild = t_total.startChild("grid_build");
  grid.rebuild(dots);
  t_rebuild.stopClock();

  // Update all the dots positions
  auto &t_updateDots = t_total.startChild("dots_update");
  dots.updateAll(aDeltaTime);
  t_updateDots.stopClock();

  // Process all collisions
  auto &t_collision = t_total.startChild("dots_collision");
  processCollisions_threaded(t_collision);
  t_collision.stopClock();

  // Render all the dots
  auto &t_render = t_total.startChild("dots_render");
  dots.renderAll(renderer, t_render);
  t_render.stopClock();
  t_total.stopClock();

  // ####################
  // ## DEBUG TIMINGS: ##
  // ####################
  static int frame = 0;
  if (++frame % 60 == 0) {
    Debug::UpdateScreenField("Grid_Build",
                             t_rebuild.getSimpleReport("Grid_Build"));
    Debug::UpdateScreenField("Dots_Update",
                             t_updateDots.getSimpleReport("Dots_Update"));
    Debug::UpdateScreenField("Dots_Collision",
                             t_collision.getSimpleReport("Dots_Collision"));
    Debug::UpdateScreenField("Dots_Render",
                             t_render.getSimpleReport("Dots_Render"));
  }
}

void Game::cullDots(Timer &timer) {
  auto &t_culling = timer.startChild("culling");

  auto &t_startThreads = t_culling.startChild("start_threads");
  const size_t numThreads = threadPool->num_threads;
  const size_t totalAlive = dots.alive_indices.size();
  const size_t dotsPerThread = totalAlive / numThreads;

  // parallelize culling
  for (size_t t = 0; t < numThreads; ++t) {
    size_t start = t * dotsPerThread;
    size_t end = (t == 0) ? totalAlive : start + dotsPerThread;

    threadPool->queueJob([this, start, end] {
      for (size_t i = start; i < end; ++i) {
        if (dots.radii[i] >= Dots::RADIUS + 3)
          dots.initDot(i);
      }
    });
  }
  t_startThreads.stopClock();

  auto &t_waitThreads = t_culling.startChild("wait_for_threads");
  threadPool->wait();
  t_waitThreads.stopClock();

  t_culling.stopClock();
}

void Game::processCollisions_threaded(Timer &timer) {
  auto &t_startThreads = timer.startChild("start_threads");

  // split grid up into columns
  const int nThreads = threadPool->num_threads;
  const size_t colsPerThread = grid.GRID_WIDTH / nThreads;

  // for each thread ...
  for (int t = 0; t < nThreads; t++) {
    // give them a bounded region in the grid
    size_t start = colsPerThread * t;
    size_t end = (t == nThreads-1) ? grid.GRID_WIDTH : start + colsPerThread;

    // queue job
    threadPool->queueJob([this, start, end] {
      // iterate through rows and columns in region
      for (size_t row = 0; row < SpatialGrid::GRID_HEIGHT; row++) {
        for (size_t col = start; col < end; col++) {
          SpatialGrid::Cell cell = grid.Grid[row][col];

          // iterate through dot indexes in cell
          for (int index = 0; index < cell.count; index++) {
            size_t i1 = cell.indices[index];
            float radius = dots.radii[index];

            // query neighbours
            grid.queryNeighbours(dots.positions_x[i1], dots.positions_y[i1],
                                 radius, [&](size_t i2) {
                                   if (i1 != i2 && i2 > i1 &&
                                       dots.radii[i2] < Dots::RADIUS + 3) {
                                     collideDotsSIMD(i1, i2);
                                   }
                                 });
          }
        }
      }
    });
  }
  t_startThreads.stopClock();

  // waiting... 😴💤
  auto &t_waitForThreads = timer.startChild("wait_for_threads");
  threadPool->wait();
  t_waitForThreads.stopClock();
}

void Game::collideDots(size_t i1, size_t i2) {
  // first check
  float p1_x = dots.positions_x[i1];
  float p1_y = dots.positions_y[i1];
  float p2_x = dots.positions_x[i2];
  float p2_y = dots.positions_y[i2];

  float diff_x = p2_x - p1_x;
  float diff_y = p2_y - p1_y;
  float distSq = diff_x * diff_x + diff_y * diff_y;

  uint8_t r1 = dots.radii[i1];
  uint8_t r2 = dots.radii[i2];
  float minDist = r1 + r2;

  // if there is no collision, exit out so we don't lock
  // any threads (very expensive, very boujee)
  if (distSq >= minDist * minDist || distSq <= 0.01f)
    return;

  // lock the mutexes, they could be colliding
  std::lock(dots_mutexes[i1], dots_mutexes[i2]);
  std::lock_guard<std::mutex> lock1(dots_mutexes[i1], std::adopt_lock);
  std::lock_guard<std::mutex> lock2(dots_mutexes[i2], std::adopt_lock);

  // we need to check again... because in the time that
  // we were locking the mutex the dots could've been accessed
  p1_x = dots.positions_x[i1];
  p1_y = dots.positions_y[i1];
  p2_x = dots.positions_x[i2];
  p2_y = dots.positions_y[i2];

  diff_x = p2_x - p1_x;
  diff_y = p2_y - p1_y;
  distSq = diff_x * diff_x + diff_y * diff_y;

  r1 = dots.radii[i1];
  r2 = dots.radii[i2];
  minDist = r1 + r2;

  // final check
  if (distSq >= minDist * minDist || distSq <= 0.01f)
    return;

  float v1_x = dots.velocities_x[i1];
  float v1_y = dots.velocities_y[i1];
  float v2_x = dots.velocities_x[i2];
  float v2_y = dots.velocities_y[i2];

  float dist = sqrt(distSq); // only sqrt when colliding
  float normal_x = diff_x / dist;
  float normal_y = diff_y / dist;

  // reflect vectors along normal
  float dotN = normal_x * v1_x + normal_y * v1_y;
  v1_x = 2.0f * normal_x * dotN;
  v1_y = 2.0f * normal_y * dotN;

  float dotDN = -normal_x * v2_x - normal_y * v2_y;
  v2_x = 2.0f * -normal_x * dotDN;
  v2_y = 2.0f * -normal_y * dotDN;

  // normalize velocities
  float imag1 = 1.f / sqrt(v1_x * v1_x + v1_y * v1_y);
  dots.velocities_x[i1] = v1_x * imag1;
  dots.velocities_y[i1] = v1_y * imag1;

  float imag2 = 1.f / sqrt(v2_x * v2_x + v2_y * v2_y);
  dots.velocities_x[i2] = v2_x * imag2;
  dots.velocities_y[i2] = v2_y * imag2;

  // Seperation, divorce
  float overlap = (minDist + 2 - dist) * 1.5f;
  dots.positions_x[i1] = p1_x - normal_x * overlap;
  dots.positions_y[i1] = p1_y - normal_y * overlap;
  dots.positions_x[i2] = p2_x + normal_x * overlap;
  dots.positions_y[i2] = p2_y + normal_y * overlap;

  dots.radii[i1] = r1 + 1;
  dots.radii[i2] = r2 + 1;
}

void Game::collideDotsSIMD(size_t i1, size_t i2) {
    // fill 128-bit registers manually for velocity and position
    __m128 pos = _mm_set_ps(dots.positions_y[i2],  dots.positions_x[i2],
                            dots.positions_y[i1],  dots.positions_x[i1]);

    // smart trick to remove one additional operation:
    // _mm_movehl_ps: moves and copies the upper 2 elements to the upper and lower elements -> [y2, x2, y2, x2]
    // _mm_sub_ps: subtractes each single-precision 32-bit float lane with the other [y2-y2, x2-x2, y2-y1, x2-x1] => [0, 0, y2-y1, x2-x1]
    __m128 diff = _mm_sub_ps(_mm_movehl_ps(pos, pos), pos);

    // computes the dot product between two 4 scalar vectors (in this case the same vector)
    // last parameter is called the imm8 parameter, an 8-bit mask
    // 0011 0001
    // ^^^^ ^^^^
    // |    |
    // |    +-- Output mask (bits 0-3)
    // +------- Input mask (bits 4-7)
    // We are telling the function to compute the dot product of the lower 2 elements,
    // and broadcast the result only to the first element
    __m128 distSq_v = _mm_dp_ps(diff, diff, 0x31);
    // copy the lower single-precision 32-bit float to a dst   [x, x, x, src] <- copies the src to dst
    float distSq = _mm_cvtss_f32(distSq_v);

    uint8_t r1 = dots.radii[i1];
    uint8_t r2 = dots.radii[i2];
    float minDist = r1 + r2;

    // first check
    if (distSq >= minDist * minDist || distSq < 0.01f)
        return;

    // lock mutexes, prevent other threads from writing to these dots
    std::lock(dots_mutexes[i1], dots_mutexes[i2]);
    std::lock_guard<std::mutex> lock1(dots_mutexes[i1], std::adopt_lock);
    std::lock_guard<std::mutex> lock2(dots_mutexes[i2], std::adopt_lock);

    // Re-check should be done again... what if the dots changed position while we were locking mutexes
    pos = _mm_set_ps(dots.positions_y[i2], dots.positions_x[i2],
                    dots.positions_y[i1], dots.positions_x[i1]);
    diff = _mm_sub_ps(_mm_movehl_ps(pos, pos), pos);

    distSq_v = _mm_dp_ps(diff, diff, 0x31); // imm8 mask: 0011 0001
    distSq = _mm_cvtss_f32(distSq_v);
    
    r1 = dots.radii[i1];
    r2 = dots.radii[i2];
    minDist = r1 + r2;
    
    // second and last check
    if (distSq >= minDist * minDist || distSq < 0.01f)
        return;

    // sqrt the lower single-precision (32-bit) float and store in the lower element of the dst
    __m128 dist_v = _mm_sqrt_ss(distSq_v);                  // only sqrt if we have a collision
    // copy the lower s-p (32-bit) float to the dst
    float dist = _mm_cvtss_f32(dist_v);
    
    // '_mm_shuffle_ps' allows us to create a new register from the elements of two registers, using a bitmask
    // 
    // The imm8 bitmask is 8 bits, each two bits corrosponding to an index a register. The first 4 bits corrospond 
    // to register a, the last two are for register b. The index corrosponds to the lane
    //  Ex:                                Is equivelent to:
    //     src register:    a  a  b  b                         dst[0] = a[3]
    //                      __ __ __ __                        dst[1] = a[1]
    //     bitmask value:   11 01 10 00                        dst[2] = b[2]
    //     index from mask:  3  1  2  0                        dst[3] = b[0]
    //     index in dst:    0  1  2  3
    //
    // By using dist_v for the a and b arguments, and 00 00 00 00 for the bitmask, we are effectively
    // broadcasting the distance value (which only occupies the lower element) to all 4 elements.
    //
    // Then we use '_mm_div_ps' which divides packed single-precision 32-bit floating-point elements in a and b
    // Ex:
    //      a = [foo0, foo1, foo2, foo3]
    //      b = [bar0, bar1, bar2, bar3]
    //      _mm_div_ps(a, b) = [foo0/bar0, foo1/bar1, foo2/bar2, foo3/bar3]
    //
    // These operations basically manually calculates the normal
    __m128 normal =
        _mm_div_ps(diff, _mm_shuffle_ps(dist_v, dist_v, 0)); // Broadcast dist, imm8 mask 0000 0000

    // set precision-single 32-bit floats in 128-bit register manually
    __m128 vel = _mm_set_ps(dots.velocities_y[i2], dots.velocities_x[i2],
                            dots.velocities_y[i1], dots.velocities_x[i1]);

    __m128 vel1 = _mm_movelh_ps(vel, vel); // [v1y, v1x, v1y, v1x]
    __m128 vel2 = _mm_movehl_ps(vel, vel); // [v2y, v2x, v2y, v2x]

    // Reflection formula: v' = v - 2 * dot(v, n) * n
    // we calculate this for both dots simultaneously
    __m128 dot1 = _mm_dp_ps(vel1, normal, 0x31); // 0x31 == 0b00110001
    __m128 dot2 = _mm_dp_ps(vel2, normal, 0b00110001);

    // set all SP 32-bit lanes to 2.0f (needed for reflection formula)
    __m128 two = _mm_set1_ps(2.0f);

    // pretty self explanatory ¯\_(ツ)_/¯
    __m128 reflection1 =
        _mm_mul_ps(two, _mm_mul_ps(_mm_shuffle_ps(dot1, dot1, 0), normal));
    __m128 reflection2 =
        _mm_mul_ps(two, _mm_mul_ps(_mm_shuffle_ps(dot2, dot2, 0), normal));

    // new velocities (original v1 is used for v2's reflection and vice versa)
    __m128 new_vel1 = _mm_sub_ps(vel2, reflection2);
    __m128 new_vel2 = _mm_sub_ps(vel1, reflection1);

    // Renormalize velocities
    __m128 len1_sq = _mm_dp_ps(new_vel1, new_vel1, 0x31);
    __m128 len2_sq = _mm_dp_ps(new_vel2, new_vel2, 0x31);
    __m128 inv_len1 = _mm_rsqrt_ss(len1_sq); // Reciprocal sqrt is faster and saves us from 2 extra division operations
    __m128 inv_len2 = _mm_rsqrt_ss(len2_sq);
        // finally normalized
    new_vel1 = _mm_mul_ps(new_vel1, _mm_shuffle_ps(inv_len1, inv_len1, 0));
    new_vel2 = _mm_mul_ps(new_vel2, _mm_shuffle_ps(inv_len2, inv_len2, 0));

    // apply separation
    float overlap = (minDist - dist) * 0.5f; 
    __m128 overlap_v = _mm_set1_ps(overlap);
    __m128 separation = _mm_mul_ps(normal, overlap_v);

    // store new positions
    __m128 new_pos1 = _mm_sub_ps(_mm_movelh_ps(pos, pos), separation);
    __m128 new_pos2 = _mm_add_ps(_mm_movehl_ps(pos, pos), separation);

    // unpack results from SIMD memory and store back to memory
    float results[4];
    _mm_store_ps(results, new_pos1);
    dots.positions_x[i1] = results[0];
    dots.positions_y[i1] = results[1];
    _mm_store_ps(results, new_pos2);
    dots.positions_x[i2] = results[0];
    dots.positions_y[i2] = results[1];

    _mm_store_ps(results, new_vel1);
    dots.velocities_x[i1] = results[0];
    dots.velocities_y[i1] = results[1];
    _mm_store_ps(results, new_vel2);
    dots.velocities_x[i2] = results[0];
    dots.velocities_y[i2] = results[1];

    // no simd for radius
    dots.radii[i1] = r1 + 1;
    dots.radii[i2] = r2 + 1;
}
