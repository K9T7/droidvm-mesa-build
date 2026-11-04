/* SPDX-License-Identifier: MIT */
#include <cstdio>
#include <cstring>
#include <memory>
#include <initializer_list>
#include "mesa_wddm_runtime_v2.h"

extern "C" void engine_layout(size_t *values);
extern "C" void engine_callbacks(void *out);
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL dual ABI line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static int32_t MWD_CALL legacy_submit(void *owner, const void *stream, uint32_t size,
                                     const mwd_reference *refs, uint32_t count)
{
   return owner == (void *)0x1234 && stream == (void *)0x5678 && size == 8 &&
      count == 1 && refs->token == (void *)0x7777 ? 0 : -1;
}

int main()
{
   // Compile the real engine header separately: identical-looking declarations
   // must also agree in layout, negotiation tags and actual callback arguments.
   size_t engine[20];
   engine_layout(engine);
   const size_t icd[] = {sizeof(mwd_callbacks_v2), offsetof(mwd_callbacks_v2, allocate),
      offsetof(mwd_callbacks_v2, submit), offsetof(mwd_callbacks_v2, submit_queue),
      sizeof(mwd_context_info), sizeof(mwd_allocation), sizeof(mwd_reference),
      sizeof(mwd_device_create_info), sizeof(mwd_submit_info), MWD_STYPE_SUPPORT_V2,
      MWD_STYPE_SUBMIT, MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2, MWD_STYPE_NATIVE_SURFACE_DEVICE_V2,
      sizeof(mwd_native_surface_device_info), offsetof(mwd_native_surface_device_info, flags),
      MWD_SUPPORT_NATIVE_SURFACE, MWD_ALLOCATION_NATIVE_SURFACE, MWD_NATIVE_SURFACE_REFERENCE,
      MWD_STYPE_NATIVE_PRESENT_SUPPORT_V2, MWD_SUPPORT_NATIVE_PRESENT};
   CHECK(!std::memcmp(engine, icd, sizeof(icd)));
   mwd_callbacks_v2 input{};
   engine_callbacks(&input);
   CHECK(mwd_callbacks_version(&input) == 2);
   mwd_callbacks common{};
   mwd_callbacks_v2 exact{};
   CHECK(mwd_callbacks_copy(&common, &exact, &input));
   CHECK(!common.submit && common.version == 2 && !std::memcmp(&input, &exact, sizeof(input)));
   mwd_allocation allocation{};
   CHECK(common.allocate((void *)0x1234, 0x10000, 0x10000, 0x800000, 4, &allocation) == 0);
   CHECK(allocation.address == 0x800000 && allocation.size == 0x10000 && allocation.flags == 4);
   mwd_reference ref{(void *)0x7777, 16, 32, 4, 0};
   CHECK(exact.submit((void *)0x1234, 0xaabbccdd, (void *)0x5678, 8, &ref, 1) == 0);
   CHECK(exact.submit_queue((void *)0x1234, (void *)0x9999, 0xaabbccdd, (void *)0x5678, 8, &ref, 1) == 0);
   CHECK(exact.submit_queue((void *)0x1234, (void *)0x9998, 0xaabbccdd, (void *)0x5678, 8, &ref, 1) < 0);
   auto v1 = std::make_unique<mwd_callbacks>(common);
   v1->version = 1; v1->size = sizeof(*v1); v1->submit = legacy_submit;
   CHECK(mwd_callbacks_version(v1.get()) == 1);
   CHECK(mwd_callbacks_copy(&common, &exact, v1.get()));
   CHECK(common.submit((void *)0x1234, (void *)0x5678, 8, &ref, 1) == 0);
   CHECK(!exact.magic && !exact.submit_queue);
   // ASan catches any attempt to read ABI2's tail from an exact ABI1 allocation.
   v1->version = 2;
   CHECK(!mwd_callbacks_version(v1.get()));
   v1->version = 1; v1->reserved = 1;
   CHECK(!mwd_callbacks_version(v1.get()));
   input.submit_queue = nullptr;
   CHECK(!mwd_callbacks_version(&input));
   CHECK(!mwd_callbacks_version(nullptr));

   mwd_native_surface_device_info native{MWD_STYPE_NATIVE_SURFACE_DEVICE_V2, nullptr,
      (void *)0x1234, MWD_SUPPORT_NATIVE_SURFACE, 0};
   CHECK(mwd_native_surface_device_valid(nullptr, 1, nullptr));
   CHECK(mwd_native_surface_device_valid(&native, 2, (void *)0x1234));
   CHECK(!mwd_native_surface_device_valid(&native, 1, (void *)0x1234));
   CHECK(!mwd_native_surface_device_valid(&native, 2, (void *)0x1235));
   CHECK(!mwd_native_surface_device_valid(&native, 0, (void *)0x1234));
   CHECK(!mwd_native_surface_device_valid(&native, 2, nullptr));
   native.flags |= MWD_SUPPORT_NATIVE_PRESENT;
   CHECK(mwd_native_surface_device_valid(&native, 2, (void *)0x1234));
   CHECK(!mwd_native_surface_device_valid(&native, 1, (void *)0x1234));
   for (uint32_t flags : {0u, 1u, 3u, 4u, UINT32_MAX}) {
      native.flags = flags;
      CHECK(!mwd_native_surface_device_valid(&native, 2, (void *)0x1234));
   }
   native.flags = MWD_SUPPORT_NATIVE_SURFACE; native.reserved = 1;
   CHECK(!mwd_native_surface_device_valid(&native, 2, (void *)0x1234));
   native.reserved = 0; native.sType = MWD_STYPE_SUPPORT_V2;
   CHECK(!mwd_native_surface_device_valid(&native, 2, (void *)0x1234));
   for (int type : {MWD_STYPE_SUPPORT, MWD_STYPE_SUPPORT_V2, MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2,
         MWD_STYPE_NATIVE_PRESENT_SUPPORT_V2}) {
      mwd_support reply{type, (void *)0x4321, 9, 9, 9, 9};
      CHECK(mwd_support_query(&reply, true));
      CHECK(reply.sType == type && reply.pNext == (void *)0x4321 && reply.magic == MWD_RUNTIME_MAGIC);
      CHECK(reply.version == (type == MWD_STYPE_SUPPORT ? 1u : 2u));
      CHECK(reply.size == (type == MWD_STYPE_SUPPORT ? sizeof(mwd_callbacks) : sizeof(mwd_callbacks_v2)));
      CHECK(reply.flags == (type == MWD_STYPE_SUPPORT ? 1u | MWD_SUPPORT_NATIVE_SURFACE :
         type == MWD_STYPE_SUPPORT_V2 ? 1u : type == MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2 ?
         MWD_SUPPORT_NATIVE_SURFACE : MWD_SUPPORT_NATIVE_PRESENT));
      CHECK(mwd_support_query(&reply, false));
      CHECK(reply.sType == type && reply.pNext == (void *)0x4321 && !reply.magic && !reply.version && !reply.size && !reply.flags);
   }
   mwd_support unknown{123, (void *)0x4321, 9, 8, 7, 6};
   const auto saved = unknown;
   CHECK(!mwd_support_query(&unknown, true) && !std::memcmp(&unknown, &saved, sizeof(unknown)));
   std::puts("PASS dual ABI: engine layout/signatures, exact callback copy, ABI1 guarded allocation and independent support queries");
   return 0;
}
