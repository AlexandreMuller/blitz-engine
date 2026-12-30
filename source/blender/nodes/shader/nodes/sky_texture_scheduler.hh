/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

/** \file
 * \ingroup shdnodes
 *
 * Per-consumer scheduling of Sky Texture maps.
 *
 * A consumer is one Sky Texture node instance, identified by the owner ID (World) UID, the UID of
 * the tree containing the source node, the source node identifier and the compute-context hash of
 * its group instances. Consumers own their queue entry, staleness clock and fallback map.
 * Only exact maps are shared between consumers (single LRU cache, single computation per key).
 * A consumer with an invalid identity is always computed synchronously (reference path).
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <system_error>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace blender::nodes::node_shader_tex_sky_cc {

struct SkyTextureCacheKey {
  int model = 0;
  int width = 0;
  int height = 0;
  std::array<float, 5> parameters = {};

  bool operator==(const SkyTextureCacheKey &other) const
  {
    return model == other.model && width == other.width && height == other.height &&
           parameters == other.parameters;
  }
};

/**
 * Stateless normalization (deadband) of map key parameters.
 *
 * Only applied to parameters that select the precomputed map texture and its LUT snapshot
 * (map sun elevation and atmosphere densities). Never applied to the logical clock or to the
 * Sun position/direction used by the disc and shaders. Applying it to the values fed to the
 * compute functions (not just to cache lookup) guarantees key, map pixels and LUT snapshot
 * all derive from the exact same floats.
 */
struct SkyMapKeyQuantization {
  float elevation_step_rad = 0.0f;
  float density_rel_step = 0.0f;
};

inline float sky_quantize_angle(const float value, const float step)
{
  if (step <= 0.0f) {
    return value;
  }
  return roundf(value / step) * step;
}

/* Geometric relative grid: ratio between adjacent grid points is (1 + rel_step); 0 maps to 0. */
inline float sky_quantize_density(const float density, const float rel_step)
{
  if (rel_step <= 0.0f || density <= 0.0f) {
    return density;
  }
  const float log_ratio = logf(1.0f + rel_step);
  const float k = roundf(logf(density) / log_ratio);
  return expf(k * log_ratio);
}

inline void normalize_sky_map_key(SkyTextureCacheKey &key, const SkyMapKeyQuantization &quant)
{
  key.parameters[0] = sky_quantize_angle(key.parameters[0], quant.elevation_step_rad);
  for (int i = 2; i <= 4; i++) {
    key.parameters[i] = sky_quantize_density(key.parameters[i], quant.density_rel_step);
  }
}

struct SkyConsumerId {
  uint32_t owner = 0;
  uint32_t tree = 0;
  int32_t node = 0;
  uint64_t context[2] = {0, 0};

  /** The UIDs and node identifier are session-local and 0 means unknown. */
  bool valid() const
  {
    return owner != 0 && tree != 0 && node > 0;
  }

  bool operator==(const SkyConsumerId &other) const
  {
    return owner == other.owner && tree == other.tree && node == other.node &&
           context[0] == other.context[0] && context[1] == other.context[1];
  }
};

struct SkyTextureCacheResult {
  std::shared_ptr<const std::vector<float>> pixels;
  bool cache_hit = false;
  bool stale = false;
  bool forced_sync = false;
  bool report_error = false;
  std::string error;
  double stale_age_ms = 0.0;
  /** Age of this consumer's staleness clock when the request was made (-1 if it was current). */
  int pending_age_ms = -1;
  bool joined_worker = false;
  int completion_age_ms = -1;
  uint64_t request_id = 0;
  std::chrono::steady_clock::time_point requested_at;
  std::optional<SkyTextureCacheKey> actual_key;
  uint64_t map_generation_id = 0;
  double map_age_ms = 0.0;
};

/** Hooks are called with the scheduler mutex held and must not call back into the scheduler. */
struct SkyTextureSchedulerHooks {
  /** A map wanted by a consumer of this owner became available (or failed). */
  std::function<void(uint32_t owner)> published;
  /** Oldest staleness start among the consumers of the owner (nullopt: none is stale). */
  std::function<void(uint32_t owner, std::optional<std::chrono::steady_clock::time_point> since)>
      stale_clock;
  std::function<uint32_t(uint32_t owner)> epoch;
  std::function<void(const char *event,
                     uint64_t request_id,
                     const SkyTextureCacheKey &key,
                     const char *reason,
                     double age_ms,
                     uint64_t generation_id,
                     const SkyConsumerId *consumer)>
      trace;
};

class SkyTextureScheduler {
 public:
  using Clock = std::chrono::steady_clock;
  using Pixels = std::shared_ptr<std::vector<float>>;
  using ComputeFn = std::function<Pixels(const SkyTextureCacheKey &)>;

  struct Config {
    size_t map_capacity = 4;
    size_t consumer_capacity = 16;
    std::chrono::milliseconds sync_deadline{250};
    std::chrono::milliseconds consumer_idle_ttl{5000};
  };

  struct Stats {
    uint64_t sync_computes = 0;
    uint64_t worker_computes = 0;
    uint64_t queued = 0;
    uint64_t superseded = 0;
    uint64_t exact_hits = 0;
    uint64_t stale_results = 0;
    uint64_t errors = 0;
  };

  SkyTextureScheduler(ComputeFn compute, SkyTextureSchedulerHooks hooks, Config config)
      : compute_(std::move(compute)), hooks_(std::move(hooks)), config_(config)
  {
  }

  ~SkyTextureScheduler()
  {
    shutdown();
  }

  SkyTextureScheduler(const SkyTextureScheduler &) = delete;
  SkyTextureScheduler &operator=(const SkyTextureScheduler &) = delete;

  /** Stop the worker; queued requests are discarded and waiting threads compute for themselves. */
  void shutdown()
  {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
      for (auto &consumer : consumers_) {
        if (consumer->queue) {
          trace("queue_discard",
                consumer->queue->id,
                consumer->queue->key,
                "shutdown",
                age_ms(consumer->queue->requested_at, Clock::now()),
                0,
                &consumer->id);
          consumer->queue.reset();
        }
      }
    }
    condition_.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

  SkyTextureCacheResult acquire(const SkyConsumerId &id,
                                const SkyTextureCacheKey &key,
                                const bool async_enabled)
  {
    SkyTextureCacheResult result;
    result.request_id = sequence_.fetch_add(1, std::memory_order_relaxed) + 1;
    result.requested_at = Clock::now();
    const uint64_t request_id = result.request_id;
    const Clock::time_point requested_at = result.requested_at;

    std::unique_lock lock(mutex_);
    trace("request", request_id, key, "material_evaluation", 0.0, 0, &id);
    const bool consumer_enabled = async_enabled && id.valid() && !stopping_;
    purge_locked(requested_at);
    Consumer *consumer = consumer_enabled ? touch_consumer_locked(id, requested_at) : nullptr;

    result.pending_age_ms = consumer && consumer->stale_since ?
                                int(age_ms(*consumer->stale_since, requested_at)) :
                                -1;
    const bool have_fallback = consumer && consumer->last_pixels &&
                               compatible(consumer->last_key, key);
    const bool deadline = have_fallback && consumer->stale_since &&
                          requested_at - *consumer->stale_since >= config_.sync_deadline;

    Entry *entry = find_entry_locked(key);
    std::string retry_error;
    bool worker_failed = false;
    if (!entry) {
      worker_failed = take_failed_locked(key, retry_error);
    }
    const char *sync_reason = !async_enabled ? "reference" :
                              !consumer      ? "unidentified_consumer" :
                              !have_fallback ? "no_compatible_fallback" :
                              deadline       ? "pending_deadline" :
                              worker_failed  ? "worker_failed" :
                                               nullptr;

    if (!entry && !sync_reason && !is_computing_locked(key) && !ensure_worker_locked()) {
      sync_reason = "worker_unavailable";
    }
    if (!entry && sync_reason) {
      result.joined_worker = wait_while_computing_locked(lock, key);
      entry = find_entry_locked(key);
      if (!entry) {
        worker_failed |= take_failed_locked(key, retry_error);
      }
      consumer = consumer_enabled ? find_consumer_locked(id) : nullptr;
    }

    if (entry) {
      entry->last_used = ++use_clock_;
      result.cache_hit = true;
      ++stats_.exact_hits;
      finish_exact_locked(consumer, *entry, result, requested_at);
      return result;
    }

    if (sync_reason) {
      return compute_synchronously_locked(lock,
                                          id,
                                          key,
                                          consumer_enabled,
                                          sync_reason,
                                          retry_error,
                                          std::move(result));
    }

    return schedule_asynchronously_locked(*consumer, key, std::move(result));
  }

  Stats stats() const
  {
    std::lock_guard lock(mutex_);
    return stats_;
  }

  size_t consumer_count() const
  {
    std::lock_guard lock(mutex_);
    return consumers_.size();
  }

  size_t map_count() const
  {
    std::lock_guard lock(mutex_);
    return entries_.size();
  }

 private:
  struct Entry {
    SkyTextureCacheKey key;
    Pixels pixels;
    Clock::time_point completed_at;
    uint64_t last_used = 0;
    uint64_t generation_id = 0;
  };

  struct Request {
    SkyTextureCacheKey key;
    uint64_t id = 0;
    Clock::time_point requested_at;
    /** Preserved when the request is superseded so continuous changes cannot starve a consumer. */
    Clock::time_point queued_since;
  };

  struct Consumer {
    SkyConsumerId id;
    uint32_t epoch = 0;
    Pixels last_pixels;
    SkyTextureCacheKey last_key;
    Clock::time_point last_completed_at;
    uint64_t last_generation = 0;
    std::optional<SkyTextureCacheKey> wanted;
    std::optional<Request> queue;
    std::optional<Clock::time_point> stale_since;
    Clock::time_point last_touched;
    uint64_t touch_order = 0;
  };

  struct Failure {
    SkyTextureCacheKey key;
    std::string error;
  };

  static bool compatible(const SkyTextureCacheKey &a, const SkyTextureCacheKey &b)
  {
    return a.model == b.model && a.width == b.width && a.height == b.height;
  }

  static double age_ms(const Clock::time_point from, const Clock::time_point to)
  {
    return std::chrono::duration<double, std::milli>(to - from).count();
  }

  void trace(const char *event,
             const uint64_t request_id,
             const SkyTextureCacheKey &key,
             const char *reason,
             const double age,
             const uint64_t generation_id,
             const SkyConsumerId *consumer) const
  {
    if (hooks_.trace) {
      hooks_.trace(event, request_id, key, reason, age, generation_id, consumer);
    }
  }

  Entry *find_entry_locked(const SkyTextureCacheKey &key)
  {
    for (Entry &entry : entries_) {
      if (entry.key == key) {
        return &entry;
      }
    }
    return nullptr;
  }

  Entry &store_locked(const SkyTextureCacheKey &key, Pixels pixels, const uint64_t generation_id)
  {
    Entry *entry = find_entry_locked(key);
    if (!entry) {
      if (entries_.size() < config_.map_capacity) {
        entries_.emplace_back();
        entry = &entries_.back();
      }
      else {
        entry = &*std::min_element(entries_.begin(), entries_.end(), [](const Entry &a, const Entry &b) {
          return a.last_used < b.last_used;
        });
      }
    }
    entry->key = key;
    entry->pixels = std::move(pixels);
    entry->completed_at = Clock::now();
    entry->last_used = ++use_clock_;
    entry->generation_id = generation_id;
    return *entry;
  }

  bool is_computing_locked(const SkyTextureCacheKey &key) const
  {
    return std::find(computing_.begin(), computing_.end(), key) != computing_.end();
  }

  void end_computing_locked(const SkyTextureCacheKey &key)
  {
    const auto it = std::find(computing_.begin(), computing_.end(), key);
    if (it != computing_.end()) {
      computing_.erase(it);
    }
  }

  /** Waiting releases the lock; the producer notifies on success, failure and shutdown. */
  bool wait_while_computing_locked(std::unique_lock<std::mutex> &lock,
                                   const SkyTextureCacheKey &key)
  {
    bool waited = false;
    while (!stopping_ && is_computing_locked(key)) {
      waited = true;
      condition_.wait(lock);
    }
    return waited;
  }

  bool take_failed_locked(const SkyTextureCacheKey &key, std::string &r_error)
  {
    for (auto it = failures_.begin(); it != failures_.end(); ++it) {
      if (it->key == key) {
        r_error = std::move(it->error);
        failures_.erase(it);
        return true;
      }
    }
    return false;
  }

  bool ensure_worker_locked()
  {
    if (stopping_) {
      return false;
    }
    if (!worker_.joinable()) {
      try {
        worker_ = std::thread([this]() { worker_main(); });
      }
      catch (const std::system_error &) {
        return false;
      }
    }
    return true;
  }

  Consumer *find_consumer_locked(const SkyConsumerId &id)
  {
    for (auto &consumer : consumers_) {
      if (consumer->id == id) {
        return consumer.get();
      }
    }
    return nullptr;
  }

  void refresh_owner_clock_locked(const uint32_t owner)
  {
    if (!hooks_.stale_clock) {
      return;
    }
    std::optional<Clock::time_point> oldest;
    for (const auto &consumer : consumers_) {
      if (consumer->id.owner == owner && consumer->stale_since &&
          (!oldest || *consumer->stale_since < *oldest))
      {
        oldest = consumer->stale_since;
      }
    }
    hooks_.stale_clock(owner, oldest);
  }

  void reset_consumer_state_locked(Consumer &consumer)
  {
    consumer.last_pixels.reset();
    consumer.wanted.reset();
    consumer.queue.reset();
    consumer.stale_since.reset();
    consumer.last_generation = 0;
  }

  /** Drops consumers that were not touched for the idle TTL or whose owner was invalidated. */
  void purge_locked(const Clock::time_point now)
  {
    std::set<uint32_t> owners;
    for (auto it = consumers_.begin(); it != consumers_.end();) {
      const Consumer &consumer = **it;
      const bool expired = now - consumer.last_touched > config_.consumer_idle_ttl;
      const bool invalidated = hooks_.epoch && hooks_.epoch(consumer.id.owner) != consumer.epoch;
      if (expired || invalidated) {
        owners.insert(consumer.id.owner);
        it = consumers_.erase(it);
      }
      else {
        ++it;
      }
    }
    for (const uint32_t owner : owners) {
      refresh_owner_clock_locked(owner);
    }
  }

  Consumer *touch_consumer_locked(const SkyConsumerId &id, const Clock::time_point now)
  {
    Consumer *consumer = find_consumer_locked(id);
    if (!consumer) {
      if (consumers_.size() >= config_.consumer_capacity) {
        const auto victim = std::min_element(
            consumers_.begin(), consumers_.end(), [](const auto &a, const auto &b) {
              return a->touch_order < b->touch_order;
            });
        const uint32_t owner = (*victim)->id.owner;
        consumers_.erase(victim);
        refresh_owner_clock_locked(owner);
      }
      consumers_.push_back(std::make_unique<Consumer>());
      consumer = consumers_.back().get();
      consumer->id = id;
      consumer->epoch = hooks_.epoch ? hooks_.epoch(id.owner) : 0;
    }
    consumer->last_touched = now;
    consumer->touch_order = ++touch_clock_;
    return consumer;
  }

  void record_selection(SkyTextureCacheResult &result,
                        const SkyTextureCacheKey &key,
                        const Pixels &pixels,
                        const Clock::time_point completed_at,
                        const uint64_t generation_id) const
  {
    result.pixels = pixels;
    result.actual_key = key;
    result.map_generation_id = generation_id;
    result.map_age_ms = age_ms(completed_at, Clock::now());
  }

  void finish_exact_locked(Consumer *consumer,
                           const Entry &entry,
                           SkyTextureCacheResult &result,
                           const Clock::time_point now)
  {
    record_selection(result, entry.key, entry.pixels, entry.completed_at, entry.generation_id);
    if (!consumer) {
      return;
    }
    result.completion_age_ms = consumer->stale_since ? int(age_ms(*consumer->stale_since, now)) :
                                                       -1;
    if (consumer->queue) {
      trace("queue_discard",
            consumer->queue->id,
            consumer->queue->key,
            consumer->queue->key == entry.key ? "cache_hit" : "superseded",
            age_ms(consumer->queue->requested_at, now),
            0,
            &consumer->id);
      consumer->queue.reset();
    }
    consumer->last_pixels = entry.pixels;
    consumer->last_key = entry.key;
    consumer->last_completed_at = entry.completed_at;
    consumer->last_generation = entry.generation_id;
    consumer->wanted.reset();
    if (consumer->stale_since) {
      consumer->stale_since.reset();
      refresh_owner_clock_locked(consumer->id.owner);
    }
  }

  /** Wakes the owners of every consumer still waiting for key and drops their queue entries. */
  void publish_locked(const SkyTextureCacheKey &key)
  {
    std::set<uint32_t> owners;
    const Clock::time_point now = Clock::now();
    for (auto &consumer : consumers_) {
      if (!consumer->wanted || !(*consumer->wanted == key)) {
        continue;
      }
      if (consumer->queue && consumer->queue->key == key) {
        trace("queue_discard",
              consumer->queue->id,
              key,
              "published",
              age_ms(consumer->queue->requested_at, now),
              0,
              &consumer->id);
        consumer->queue.reset();
      }
      owners.insert(consumer->id.owner);
    }
    if (hooks_.published) {
      for (const uint32_t owner : owners) {
        hooks_.published(owner);
      }
    }
  }

  SkyTextureCacheResult compute_synchronously_locked(std::unique_lock<std::mutex> &lock,
                                                     const SkyConsumerId &id,
                                                     const SkyTextureCacheKey &key,
                                                     const bool consumer_enabled,
                                                     const char *sync_reason,
                                                     const std::string &retry_error,
                                                     SkyTextureCacheResult result)
  {
    const bool forced = std::string_view(sync_reason) == "pending_deadline";
    trace("sync_start",
          result.request_id,
          key,
          sync_reason,
          age_ms(result.requested_at, Clock::now()),
          0,
          &id);
    computing_.push_back(key);
    lock.unlock();
    Pixels pixels;
    std::string error;
    compute_safely(key, pixels, error);
    lock.lock();
    end_computing_locked(key);
    condition_.notify_all();
    ++stats_.sync_computes;
    Consumer *consumer = consumer_enabled ? find_consumer_locked(id) : nullptr;
    const Clock::time_point now = Clock::now();

    if (pixels) {
      Entry &entry = store_locked(key, pixels, result.request_id);
      result.forced_sync = forced;
      result.stale_age_ms = forced ? std::max(result.pending_age_ms, 0) : 0.0;
      result.report_error = !retry_error.empty();
      result.error = retry_error;
      finish_exact_locked(consumer, entry, result, now);
      publish_locked(key);
      trace("sync_complete",
            result.request_id,
            key,
            sync_reason,
            age_ms(result.requested_at, now),
            result.request_id,
            &id);
      return result;
    }

    ++stats_.errors;
    result.report_error = true;
    result.error = std::move(error);
    result.forced_sync = forced;
    if (consumer && consumer->last_pixels && compatible(consumer->last_key, key)) {
      result.stale = true;
      ++stats_.stale_results;
      result.stale_age_ms = std::max(result.pending_age_ms, 0);
      if (!consumer->stale_since) {
        consumer->stale_since = result.requested_at;
        refresh_owner_clock_locked(consumer->id.owner);
      }
      record_selection(result,
                       consumer->last_key,
                       consumer->last_pixels,
                       consumer->last_completed_at,
                       consumer->last_generation);
    }
    trace("sync_error", result.request_id, key, sync_reason, age_ms(result.requested_at, now), 0, &id);
    publish_locked(key);
    return result;
  }

  SkyTextureCacheResult schedule_asynchronously_locked(Consumer &consumer,
                                                       const SkyTextureCacheKey &key,
                                                       SkyTextureCacheResult result)
  {
    if (!consumer.stale_since) {
      consumer.stale_since = result.requested_at;
      refresh_owner_clock_locked(consumer.id.owner);
    }
    consumer.wanted = key;
    if (is_computing_locked(key)) {
      /* Someone is already computing exactly this map; publication will wake this consumer. */
      if (consumer.queue) {
        trace("queue_discard",
              consumer.queue->id,
              consumer.queue->key,
              "computing_elsewhere",
              age_ms(consumer.queue->requested_at, result.requested_at),
              0,
              &consumer.id);
        consumer.queue.reset();
      }
    }
    else if (!consumer.queue || !(consumer.queue->key == key)) {
      Clock::time_point queued_since = result.requested_at;
      if (consumer.queue) {
        queued_since = consumer.queue->queued_since;
        ++stats_.superseded;
        trace("queue_discard",
              consumer.queue->id,
              consumer.queue->key,
              "superseded",
              age_ms(consumer.queue->requested_at, result.requested_at),
              0,
              &consumer.id);
      }
      consumer.queue = Request{key, result.request_id, result.requested_at, queued_since};
      ++stats_.queued;
      trace("queue",
            result.request_id,
            key,
            "cache_miss",
            age_ms(queued_since, result.requested_at),
            0,
            &consumer.id);
      condition_.notify_all();
    }

    result.stale = true;
    ++stats_.stale_results;
    result.stale_age_ms = std::max(result.pending_age_ms, 0);
    record_selection(result,
                     consumer.last_key,
                     consumer.last_pixels,
                     consumer.last_completed_at,
                     consumer.last_generation);
    return result;
  }

  void compute_safely(const SkyTextureCacheKey &key, Pixels &r_pixels, std::string &r_error)
  {
    try {
      r_pixels = compute_(key);
      if (!r_pixels) {
        r_error = "computation returned no map";
      }
    }
    catch (const std::exception &exception) {
      r_pixels.reset();
      r_error = exception.what();
    }
    catch (...) {
      r_pixels.reset();
      r_error = "unknown computation failure";
    }
  }

  /** Oldest queued request whose map is neither cached nor being computed. */
  Consumer *next_request_locked()
  {
    Consumer *best = nullptr;
    for (auto &consumer : consumers_) {
      if (!consumer->queue) {
        continue;
      }
      if (find_entry_locked(consumer->queue->key)) {
        trace("queue_discard",
              consumer->queue->id,
              consumer->queue->key,
              "cache_hit",
              age_ms(consumer->queue->requested_at, Clock::now()),
              0,
              &consumer->id);
        consumer->queue.reset();
        continue;
      }
      if (is_computing_locked(consumer->queue->key)) {
        continue;
      }
      if (!best || consumer->queue->queued_since < best->queue->queued_since) {
        best = consumer.get();
      }
    }
    return best;
  }

  void worker_main()
  {
    std::unique_lock lock(mutex_);
    while (true) {
      Consumer *consumer = nullptr;
      condition_.wait(lock, [&]() {
        if (stopping_) {
          return true;
        }
        consumer = next_request_locked();
        return consumer != nullptr;
      });
      if (stopping_) {
        return;
      }
      const Request request = *consumer->queue;
      const SkyConsumerId id = consumer->id;
      consumer->queue.reset();
      computing_.push_back(request.key);
      trace("worker_start",
            request.id,
            request.key,
            "queued",
            age_ms(request.requested_at, Clock::now()),
            0,
            &id);
      lock.unlock();
      const Clock::time_point compute_started_at = Clock::now();
      Pixels pixels;
      std::string error;
      compute_safely(request.key, pixels, error);
      const double compute_ms = age_ms(compute_started_at, Clock::now());
      lock.lock();
      end_computing_locked(request.key);
      if (stopping_) {
        condition_.notify_all();
        return;
      }
      trace("worker_compute_end",
            request.id,
            request.key,
            pixels ? "computed" : "compute_failed",
            compute_ms,
            0,
            &id);
      if (pixels) {
        store_locked(request.key, pixels, request.id);
        ++stats_.worker_computes;
        trace("worker_complete",
              request.id,
              request.key,
              "cache_stored",
              age_ms(request.requested_at, Clock::now()),
              request.id,
              &id);
      }
      else {
        ++stats_.errors;
        failures_.push_back({request.key, std::move(error)});
        if (failures_.size() > 8) {
          failures_.erase(failures_.begin());
        }
        trace("worker_error",
              request.id,
              request.key,
              "compute_or_store_failed",
              age_ms(request.requested_at, Clock::now()),
              0,
              &id);
      }
      publish_locked(request.key);
      condition_.notify_all();
    }
  }

  ComputeFn compute_;
  SkyTextureSchedulerHooks hooks_;
  Config config_;

  mutable std::mutex mutex_;
  std::condition_variable condition_;
  std::vector<Entry> entries_;
  std::vector<std::unique_ptr<Consumer>> consumers_;
  std::vector<SkyTextureCacheKey> computing_;
  std::vector<Failure> failures_;
  std::thread worker_;
  std::atomic<uint64_t> sequence_{0};
  uint64_t use_clock_ = 0;
  uint64_t touch_clock_ = 0;
  Stats stats_;
  bool stopping_ = false;
};

}  // namespace blender::nodes::node_shader_tex_sky_cc
