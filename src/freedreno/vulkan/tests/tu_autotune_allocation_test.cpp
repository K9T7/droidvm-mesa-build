// SPDX-License-Identifier: MIT
// Controlled allocation/emission peers; actual production methods inserted by runner.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
using VkResult = int;
constexpr VkResult VK_SUCCESS = 0;
static int allocation_result, allocations, emissions, processed, retirements, preempt;
alignas(16) static uint8_t backing[1024];
struct rp_gpu_data { alignas(16) uint64_t start; alignas(16) uint64_t end; };
struct tile_gpu_data { uint64_t start, end; };
struct tu_suballoc_bo { uint64_t iova = 0; };
struct tu_suballocator {};
struct tu_cs {};
struct tu_cmd_buffer {};
static VkResult tu_suballoc_bo_alloc(tu_suballoc_bo *bo, tu_suballocator *, size_t bytes, size_t alignment)
{
   ++allocations;
   assert(bytes <= sizeof(backing) && alignment == 16);
   // A failure leaves no valid GPU address; it must never reach emission.
   bo->iova = allocation_result ? UINT64_MAX : 0x1000;
   return allocation_result;
}
static void *tu_suballoc_bo_map(tu_suballoc_bo *bo)
{
   assert(bo->iova == 0x1000);
   return backing;
}
#define mesa_loge(...) ((void)0)
#define at_log_base(...) ((void)0)
static bool fence_before(uint32_t a, uint32_t b) { return int32_t(a-b) < 0; }
struct tu_autotune;
struct global_data { uint32_t autotune_fence = 0; };
struct tu_device { tu_autotune *autotune; global_data *global_bo_map; };
struct history_peer {
   template<typename E> void process(E &entry, tu_autotune &) {
      if (!entry.is_allocated()) throw std::runtime_error("unbacked profiling entry reached CPU read");
      ++processed;
   }
};
struct tu_autotune {
   std::mutex suballoc_mutex;
   tu_suballocator suballoc;
   tu_device *device;
   struct rp_entry {
      tu_device *device;
      tu_suballoc_bo bo;
      uint8_t *map = nullptr;
      bool sysmem = false;
      uint32_t tile_count = 0;
      history_peer *history;
      // ENTRY_METHODS
      void emit() {
         if (!is_allocated() || bo.iova != 0x1000)
            throw std::runtime_error("unbacked profiling entry reached GPU emission");
         ++emissions;
      }
      void emit_rp_start(tu_cmd_buffer *, tu_cs *) { emit(); }
      void emit_rp_end(tu_cmd_buffer *, tu_cs *) { emit(); }
      void emit_tile_start(tu_cmd_buffer *, tu_cs *, uint32_t) { emit(); }
      void emit_tile_end(tu_cmd_buffer *, tu_cs *, uint32_t) { emit(); }
   };
   using rp_ctx_t = rp_entry *;
   struct rp_entry_batch {
      bool active = true;
      uint32_t fence = 0;
      std::vector<std::shared_ptr<rp_entry>> entries;
      void mark_inactive() { assert(active); active = false; ++retirements; }
   };
   std::deque<std::shared_ptr<rp_entry_batch>> active_batches;
   void process_batch_preempt_data(rp_entry_batch &) { ++preempt; }
   void begin_renderpass(tu_cmd_buffer *, tu_cs *, rp_ctx_t, bool, uint32_t);
   void end_renderpass(tu_cmd_buffer *, tu_cs *, rp_ctx_t);
   void begin_tile(tu_cmd_buffer *, tu_cs *, rp_ctx_t, uint32_t);
   void end_tile(tu_cmd_buffer *, tu_cs *, rp_ctx_t, uint32_t);
   void process_entries();
};
// AUTOTUNE_METHODS
int main()
{
   try {
      tu_autotune at;
      global_data global;
      tu_device dev{&at, &global}; at.device = &dev;
      history_peer history;
      tu_cs cs; tu_cmd_buffer cmd;
      auto make_entry = [&] {
         auto e = std::make_shared<tu_autotune::rp_entry>();
         e->device = &dev; e->history = &history; return e;
      };
      for (int error : {-1, -2, -5}) {
         allocation_result = error;
         auto failed = make_entry();
         int before = emissions;
         at.begin_renderpass(&cmd, &cs, failed.get(), false, 2);
         at.begin_tile(&cmd, &cs, failed.get(), 0);
         at.end_tile(&cmd, &cs, failed.get(), 0);
         at.end_renderpass(&cmd, &cs, failed.get());
         assert(emissions == before && !failed->is_allocated());
         auto batch = std::make_shared<tu_autotune::rp_entry_batch>();
         batch->fence = 1; batch->entries.push_back(failed);
         at.active_batches.push_back(batch); global.autotune_fence = 1;
         at.process_entries();
         assert(!batch->active && at.active_batches.empty() && processed == 0);
      }
      // A batch may contain an entry selected for tuning but never emitted.
      auto unrecorded = make_entry();
      allocation_result = VK_SUCCESS;
      auto valid = make_entry();
      at.begin_renderpass(&cmd, &cs, valid.get(), false, 2);
      at.begin_tile(&cmd, &cs, valid.get(), 0);
      at.end_tile(&cmd, &cs, valid.get(), 0);
      at.end_renderpass(&cmd, &cs, valid.get());
      assert(emissions == 4 && valid->is_allocated());
      auto batch = std::make_shared<tu_autotune::rp_entry_batch>();
      batch->fence = 5; batch->entries = {unrecorded, valid};
      at.active_batches.push_back(batch); global.autotune_fence = 4;
      at.process_entries();
      assert(batch->active && processed == 0); // Never consume pending GPU data.
      global.autotune_fence = 5; at.process_entries();
      assert(!batch->active && processed == 1 && at.active_batches.empty());
      // Retained entries can be submitted again; valid samples still process.
      batch->active = true; batch->fence = 6; at.active_batches.push_back(batch);
      global.autotune_fence = 6; at.process_entries(); assert(processed == 2);
      // Fence wrap must retain existing retirement ordering.
      batch->active = true; batch->fence = 1; at.active_batches.push_back(batch);
      global.autotune_fence = 0xffffffff; at.process_entries(); assert(batch->active);
      global.autotune_fence = 1; at.process_entries(); assert(processed == 3);
      at.begin_renderpass(&cmd, &cs, nullptr, true, 0);
      at.end_renderpass(&cmd, &cs, nullptr);
      at.begin_tile(&cmd, &cs, nullptr, 0); at.end_tile(&cmd, &cs, nullptr, 0);
      assert(allocations == 4 && emissions == 4 && retirements == 6 && preempt == 6);
      std::puts("PASS actual autotune methods: failed/unrecorded entries, GPU emission, CPU reads, mixed batch, fence ordering, reuse and wrap");
      return 0;
   } catch (const std::exception &e) {
      std::fprintf(stderr, "FAIL %s\n", e.what()); return 1;
   }
}
