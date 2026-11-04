/* SPDX-License-Identifier: MIT */
/* Exact production functions are included by the source-bound runner. Metadata
 * only: constructed physical-device input, no KMT/Vulkan instance or GPU work. */
#include "tu_device.h"
#include "tu_knl.h"
#include "tu_knl_wddm.h"
#include "mesa_wddm_memory_profile.h"
#include "backend.h"
#include "util/u_atomic.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL memory profile line %d: %s\n", __LINE__, #x); return 1; } } while (0)

/* Budget is not part of this query. Abort if the production dispatch routes to
 * that unrelated branch, rather than fabricating a budget result. */
static uint64_t tu_get_budget_memory(tu_physical_device *) { std::abort(); }
#include "memory_profile_source.generated.inc"

static unsigned mutation, metadata_calls;
static VKAPI_ATTR void VKAPI_CALL profile_properties(VkPhysicalDevice handle, VkPhysicalDeviceProperties2 *props) {
   auto *physical = tu_physical_device_from_handle(handle);
   auto *id = static_cast<VkPhysicalDeviceIDProperties *>(props->pNext);
   auto *driver = static_cast<VkPhysicalDeviceDriverProperties *>(id->pNext);
   auto *support = static_cast<mwd_support *>(driver->pNext);
   id->deviceLUIDValid = VK_TRUE; id->deviceNodeMask = mutation == 10 ? 2 : 1;
   std::memcpy(id->deviceLUID, &physical->wddm_adapter.luid, 8);
   driver->driverID = mutation == 11 ? VK_DRIVER_ID_MESA_LLVMPIPE : VK_DRIVER_ID_MESA_TURNIP;
   mwd_support_query(support, true); // Actual unchanged ABI2 support producer.
   if (mutation == 12) support->size--;
   if (mutation == 13) support->flags |= MWD_SUPPORT_NATIVE_SURFACE;
}
static VKAPI_ATTR void VKAPI_CALL profile_memory(VkPhysicalDevice physical, VkPhysicalDeviceMemoryProperties2 *props) {
   ++metadata_calls;
   if (mutation == 1) return; // A legacy producer does not recognize the node.
   tu_GetPhysicalDeviceMemoryProperties2(physical, props);
   auto *raw = static_cast<mwd_memory_profile_v1 *>(props->pNext);
   switch (mutation) {
   case 2: raw->size--; break;
   case 3: raw->reserved[0] = 1; break;
   case 4: raw->known_mask |= 4; break;
   case 5: raw->known_mask &= ~MWD_MEMORY_CACHED_COHERENT_AVAILABLE; break; // value outside known
   case 6: raw->reset_generation++; break;
   case 7: raw->luid[0] ^= 1; break;
   case 8: props->memoryProperties.memoryTypeCount = VK_MAX_MEMORY_TYPES + 1; break;
   case 9: props->memoryProperties.memoryTypes[0].heapIndex = props->memoryProperties.memoryHeapCount; break;
   case 14: raw->known_mask = raw->value_mask = MWD_MEMORY_RETAINS_OWNED_BACKING; break;
   case 15: raw->value_mask &= ~MWD_MEMORY_RETAINS_OWNED_BACKING; break;
   case 16: props->memoryProperties.memoryHeaps[0].size = 0; break;
   case 17: props->memoryProperties.memoryTypeCount = 1; break; // Valid, but no WB witness.
   case 18: raw->version++; break;
   }
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL profile_loader(VkInstance, const char *name) {
   if (!std::strcmp(name, "vkGetPhysicalDeviceProperties2")) return reinterpret_cast<PFN_vkVoidFunction>(profile_properties);
   if (!std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties2")) return reinterpret_cast<PFN_vkVoidFunction>(profile_memory);
   return nullptr;
}

int main()
{
   static_assert(sizeof(mwd_memory_profile_v1) == (sizeof(void *) == 8 ? 64 : 56));
   static_assert(offsetof(mwd_memory_profile_v1, reset_generation) == (sizeof(void *) == 8 ? 40 : 32));
   tu_knl knl{}; knl.name = "wddm";
   tu_instance instance{}; instance.knl = &knl;
   auto *physical = new tu_physical_device{};
   physical->instance = &instance;
   physical->heap.size = 0x40000000;
   physical->heap.flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
   physical->memory.type_count = 3;
   physical->memory.types[0] = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
   physical->memory.types[1] = physical->memory.types[0] | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
   physical->memory.types[2] = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT; // AHB class remains present.
   physical->has_cached_coherent_memory = true;
   physical->wddm_adapter.luid = {0x12345678, 0x1234};
   auto &info = physical->wddm_adapter.private_info;
   info.Header.Magic = VIOGPU_WDDM_ABI_MAGIC; info.Header.Version = VIOGPU_WDDM_ABI_VERSION;
   info.Header.Size = sizeof(info); info.ResetGeneration = 7;
   info.MsmMajorVersion = 1; info.MsmMinorVersion = 9;
   info.GpuId = 740; info.ChipId = 0x07040000; info.GmemSize = 0x100000;
   info.PriorityCount = 1; info.HasCachedCoherentMemory = 1;
   mwd_memory_profile_v1 profile{}; profile.sType = MWD_STYPE_MEMORY_PROFILE_V1;
   VkBaseOutStructure tail{static_cast<VkStructureType>(0x7ffe1111), nullptr}; profile.pNext = &tail;
   VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
   props.pNext = &profile;
   tu_GetPhysicalDeviceMemoryProperties2(tu_physical_device_to_handle(physical), &props);
   CHECK(props.memoryProperties.memoryTypeCount == 3 && props.memoryProperties.memoryHeapCount == 1);
   CHECK(props.memoryProperties.memoryHeaps[0].size == physical->heap.size);
   for (unsigned i=0;i<3;i++) CHECK(props.memoryProperties.memoryTypes[i].propertyFlags == physical->memory.types[i]);
   std::printf("observed query magic=%08x version=%u known=%u value=%u\n", profile.magic, profile.version, profile.known_mask, profile.value_mask);
   CHECK(profile.magic == MWD_MEMORY_PROFILE_MAGIC);
   CHECK(profile.version == 1 && profile.size == sizeof(profile) && profile.profile == MWD_MEMORY_PROFILE_OWNED_RUNTIME2);
   CHECK(profile.sType == MWD_STYPE_MEMORY_PROFILE_V1 && profile.pNext == &tail);
   CHECK(profile.known_mask == 3 && profile.value_mask == 3 && !profile.reserved[0] && !profile.reserved[1]);
   CHECK(!std::memcmp(profile.luid, &physical->wddm_adapter.luid, 8) && profile.reset_generation == 7);
   vkdu_memory_expectation expected{};
   std::memcpy(expected.luid, &physical->wddm_adapter.luid, 8); expected.generation = 7;
   expected.cached_coherent = {1, 1}; expected.owned_allocations_only = {1, 1};
   vkdu_memory_facts facts{};
   const auto query = [&]() { return vkdu_memory_facts_for_device(profile_loader, VK_NULL_HANDLE,
       tu_physical_device_to_handle(physical), &expected, &facts); };
   CHECK(query() == S_OK && vkdu_memory_facts_qualified(&facts));
   CHECK(facts.coherent_cached_types == 2 && !facts.raw.pNext && !facts.gpu_va_bits_known && !facts.gpu_va_bits);
   // Additional AHB and noncoherent cached types cannot poison the source-bound
   // owned profile. They stay visible in the returned real property snapshot.
   physical->memory.type_count = 4;
   physical->memory.types[3] = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
   CHECK(query() == S_OK && vkdu_memory_facts_qualified(&facts) && facts.properties.memoryTypeCount == 4);
   CHECK(facts.properties.memoryTypes[2].propertyFlags == VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT && facts.coherent_cached_types == 2);
   for (unsigned i=1;i<=18;i++) {
      mutation = i; std::memset(&facts, 0xa5, sizeof(facts));
      const auto saved = facts; const auto hr = query();
      if (i == 14 || i == 15 || i == 17) {
         CHECK(hr == S_OK && !facts.uma.known && !facts.io_coherent.known && !facts.cache_coherent.known);
         CHECK(!facts.uma.value && !facts.io_coherent.value && !facts.cache_coherent.value && !facts.gpu_va_bits_known);
         if (i == 15) CHECK((facts.raw.known_mask & 1) && !(facts.raw.value_mask & 1));
      } else {
         CHECK(hr == (i == 6 || i == 7 ? DXGI_ERROR_DEVICE_REMOVED : DXGI_ERROR_UNSUPPORTED));
         CHECK(!std::memcmp(&facts, &saved, sizeof(facts)));
      }
   }
   mutation = 0;
   // Known false is copied from actual producer metadata; it is not three
   // fabricated false architecture facts, nor a successful qualification.
   info.HasCachedCoherentMemory = 0; physical->has_cached_coherent_memory = false;
   physical->memory.type_count = 1; expected.cached_coherent.value = 0;
   CHECK(query() == S_OK && facts.raw.known_mask == 3 && facts.raw.value_mask == 1);
   CHECK(!facts.uma.known && !facts.io_coherent.known && !facts.cache_coherent.known);
   expected.cached_coherent.value = 1;
   CHECK(query() == DXGI_ERROR_DEVICE_REMOVED);
   info.HasCachedCoherentMemory = 1; physical->has_cached_coherent_memory = true;
   physical->memory.type_count = 4;
   expected.owned_allocations_only = {0,0};
   CHECK(query() == S_OK && !facts.uma.known && !facts.cache_coherent.known);
   expected.owned_allocations_only = {1,1};
   // The producer invalidates the complete payload for malformed or internally
   // contradictory identity rather than manufacturing known false.
   for (unsigned i=0;i<5;i++) {
      const auto saved_info = info; const auto saved_luid = physical->wddm_adapter.luid;
      if (i == 0) info.HasCachedCoherentMemory = 2;
      else if (i == 1) info.Reserved[0] = 1;
      else if (i == 2) info.ResetGeneration = 0;
      else if (i == 3) physical->wddm_adapter.luid = {};
      else physical->has_cached_coherent_memory = false;
      CHECK(query() == (i == 3 ? DXGI_ERROR_DEVICE_REMOVED : DXGI_ERROR_UNSUPPORTED));
      info = saved_info; physical->wddm_adapter.luid = saved_luid; physical->has_cached_coherent_memory = true;
   }
   CHECK(query() == S_OK && vkdu_memory_facts_qualified(&facts));
   delete physical;
   std::puts("PASS actual memory-properties producer: typed selected identity, unchanged arrays and pNext");
   std::puts("PASS actual paired consumer: ABI2/identity/generation, bad-shape canaries, raw false/unknown, extra AHB/noncoherent types, GPUVA unknown");
   return 0;
}
