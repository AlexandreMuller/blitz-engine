/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "sky_nishita.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace {

struct OwnerState {
  uint64_t generation = 0;
  int64_t pending_since_ns = 0;
  uint32_t epoch = 0;
};

std::atomic<int> g_sky_map_async_users{0};
std::atomic<uint32_t> g_sky_map_epoch_sequence{0};
std::mutex g_owner_mutex;
std::unordered_map<uint32_t, OwnerState> g_owners;

int64_t monotonic_now_ns()
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

void SKY_sky_map_async_acquire()
{
  g_sky_map_async_users.fetch_add(1, std::memory_order_relaxed);
}

void SKY_sky_map_async_release()
{
  int users = g_sky_map_async_users.load(std::memory_order_relaxed);
  while (users > 0 &&
         !g_sky_map_async_users.compare_exchange_weak(
             users, users - 1, std::memory_order_relaxed))
  {
  }
  assert(users > 0);
}

bool SKY_sky_map_async_enabled()
{
  return g_sky_map_async_users.load(std::memory_order_relaxed) > 0;
}

uint64_t SKY_sky_map_owner_generation_get(const uint32_t owner)
{
  std::lock_guard lock(g_owner_mutex);
  const auto state = g_owners.find(owner);
  return state == g_owners.end() ? 0 : state->second.generation;
}

void SKY_sky_map_owner_generation_advance(const uint32_t owner)
{
  std::lock_guard lock(g_owner_mutex);
  g_owners[owner].generation++;
}

void SKY_sky_map_owner_pending_set(const uint32_t owner, const int64_t since_steady_ns)
{
  std::lock_guard lock(g_owner_mutex);
  g_owners[owner].pending_since_ns = since_steady_ns;
}

int SKY_sky_map_owner_pending_age_ms(const uint32_t owner)
{
  std::lock_guard lock(g_owner_mutex);
  const auto state = g_owners.find(owner);
  if (state == g_owners.end() || state->second.pending_since_ns == 0) {
    return -1;
  }
  return int((monotonic_now_ns() - state->second.pending_since_ns) / 1000000);
}

uint32_t SKY_sky_map_owner_epoch_get(const uint32_t owner)
{
  std::lock_guard lock(g_owner_mutex);
  const auto state = g_owners.find(owner);
  return state == g_owners.end() ? 0 : state->second.epoch;
}

void SKY_sky_map_owner_invalidate(const uint32_t owner)
{
  std::lock_guard lock(g_owner_mutex);
  OwnerState &state = g_owners[owner];
  state.epoch = g_sky_map_epoch_sequence.fetch_add(1, std::memory_order_relaxed) + 1;
  state.pending_since_ns = 0;
  state.generation++;
}
