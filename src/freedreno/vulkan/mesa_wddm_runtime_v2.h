/* SPDX-License-Identifier: MIT */
#ifndef MESA_WDDM_RUNTIME_V2_H
#define MESA_WDDM_RUNTIME_V2_H

#include "mesa_wddm_runtime.h"
#include <string.h>

/* Keep the complete ABI1 header and its support query unchanged. ABI2 has a
 * different submit signature, so it must never be cast to an ABI1 callback.
 * A separate query tag prevents old clients from observing a changed reply. */
#define MWD_RUNTIME_ABI_VERSION_2 2u
#define MWD_STYPE_SUPPORT_V2 0x7fff2335
#define MWD_STYPE_SUBMIT 0x7fff2333
/* Optional ABI2 image protocol. The original ABI2 query must keep flags == 1
 * so existing heap-only clients can continue to negotiate exactly. */
#define MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2 0x7fff2336
#define MWD_STYPE_NATIVE_SURFACE_DEVICE_V2 0x7fff2337
/* Native image barriers enter the access-reference list. This is preparation
 * support, not a claim that system D3D12 Present is implemented. */
#define MWD_STYPE_NATIVE_PRESENT_SUPPORT_V2 0x7fff2338
#define MWD_SUPPORT_NATIVE_PRESENT 0x4u

struct mwd_native_surface_device_info {
   int32_t sType;
   const void *pNext;
   void *owner;
   uint32_t flags, reserved;
};

static inline int mwd_native_surface_features_valid(uint32_t version, uint32_t flags)
{
   return !flags || (version == MWD_RUNTIME_ABI_VERSION_2 &&
      (flags == MWD_SUPPORT_NATIVE_SURFACE || flags == (MWD_SUPPORT_NATIVE_SURFACE | MWD_SUPPORT_NATIVE_PRESENT)));
}

static inline int mwd_native_surface_device_valid(const struct mwd_native_surface_device_info *info,
                                                  uint32_t version, const void *owner)
{
   return !info || (info->sType == MWD_STYPE_NATIVE_SURFACE_DEVICE_V2 &&
      info->owner && info->owner == owner && !info->reserved &&
      (info->flags & MWD_SUPPORT_NATIVE_SURFACE) &&
      mwd_native_surface_features_valid(version, info->flags));
}

struct mwd_callbacks_v2 {
   uint32_t magic, version, size, reserved;
   int32_t (MWD_CALL *context)(void *owner, struct mwd_context_info *info);
   int32_t (MWD_CALL *allocate)(void *owner, uint64_t size, uint64_t alignment,
                               uint64_t preferred_iova, uint32_t flags, struct mwd_allocation *allocation);
   int32_t (MWD_CALL *retain)(void *owner, void *token, struct mwd_allocation *allocation);
   int32_t (MWD_CALL *release)(void *owner, void *token);
   int32_t (MWD_CALL *map)(void *owner, void *token, void **mapping, uint32_t *handle);
   int32_t (MWD_CALL *unmap)(void *owner, void *token);
   int32_t (MWD_CALL *submit)(void *owner, uint32_t fence, const void *stream, uint32_t stream_size,
                             const struct mwd_reference *references, uint32_t count);
   int32_t (MWD_CALL *completed)(void *owner, uint32_t *fence);
   int32_t (MWD_CALL *status)(void *owner);
   int32_t (MWD_CALL *queue_retain)(void *owner, void *queue);
   int32_t (MWD_CALL *queue_release)(void *owner, void *queue);
   int32_t (MWD_CALL *submit_queue)(void *owner, void *queue, uint32_t fence,
                                   const void *stream, uint32_t stream_size,
                                   const struct mwd_reference *references, uint32_t count);
};

struct mwd_submit_info {
   int32_t sType;
   const void *pNext;
   void *owner;
   void *queue;
};

static inline int mwd_support_query(struct mwd_support *reply, int available)
{
   if (!reply || (reply->sType != MWD_STYPE_SUPPORT && reply->sType != MWD_STYPE_SUPPORT_V2 &&
                  reply->sType != MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2 &&
                  reply->sType != MWD_STYPE_NATIVE_PRESENT_SUPPORT_V2))
      return 0;
   reply->magic = reply->version = reply->size = reply->flags = 0;
   if (available) {
      reply->magic = MWD_RUNTIME_MAGIC;
      if (reply->sType != MWD_STYPE_SUPPORT) {
         reply->version = MWD_RUNTIME_ABI_VERSION_2;
         reply->size = sizeof(struct mwd_callbacks_v2);
         reply->flags = reply->sType == MWD_STYPE_SUPPORT_V2 ? 1 :
            reply->sType == MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2 ? MWD_SUPPORT_NATIVE_SURFACE : MWD_SUPPORT_NATIVE_PRESENT;
      } else {
         reply->version = MWD_RUNTIME_ABI_VERSION;
         reply->size = sizeof(struct mwd_callbacks); reply->flags = 1 | MWD_SUPPORT_NATIVE_SURFACE;
      }
   }
   return 1;
}

static inline uint32_t mwd_callbacks_version(const void *callbacks)
{
   uint32_t header[4];
   if (!callbacks)
      return 0;
   memcpy(header, callbacks, sizeof(header));
   if (header[0] != MWD_RUNTIME_MAGIC || header[3])
      return 0;
   if (header[1] == MWD_RUNTIME_ABI_VERSION && header[2] == sizeof(struct mwd_callbacks))
      return mwd_callbacks_valid((const struct mwd_callbacks *)callbacks) ? header[1] : 0;
   if (header[1] != MWD_RUNTIME_ABI_VERSION_2 || header[2] != sizeof(struct mwd_callbacks_v2))
      return 0;
   const struct mwd_callbacks_v2 *cb = (const struct mwd_callbacks_v2 *)callbacks;
   return cb->context && cb->allocate && cb->retain && cb->release && cb->map && cb->unmap &&
      cb->submit && cb->completed && cb->status && cb->queue_retain && cb->queue_release &&
      cb->submit_queue ? header[1] : 0;
}

/* Only operations whose exact type is unchanged are normalized. submit stays
 * null for ABI2 and is dispatched explicitly with its real fence argument. */
static inline int mwd_callbacks_copy(struct mwd_callbacks *v1, struct mwd_callbacks_v2 *v2,
                                     const void *source)
{
   const uint32_t version = mwd_callbacks_version(source);
   if (!version)
      return 0;
   memset(v1, 0, sizeof(*v1));
   memset(v2, 0, sizeof(*v2));
   if (version == MWD_RUNTIME_ABI_VERSION) {
      memcpy(v1, source, sizeof(*v1));
   } else {
      memcpy(v2, source, sizeof(*v2));
      v1->magic = v2->magic; v1->version = v2->version; v1->size = v2->size;
      v1->context = v2->context; v1->allocate = v2->allocate;
      v1->retain = v2->retain; v1->release = v2->release;
      v1->map = v2->map; v1->unmap = v2->unmap;
      v1->completed = v2->completed; v1->status = v2->status;
   }
   return 1;
}
#endif
