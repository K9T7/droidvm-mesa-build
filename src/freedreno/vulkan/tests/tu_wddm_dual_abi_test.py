#!/usr/bin/env python3
"""Compare real ICD and engine headers, then execute both callback signatures."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ENGINE = r'''
#include "mesa_wddm_runtime.h"
#include <cstring>
extern "C" void engine_layout(size_t *out) {
   const size_t values[] = {sizeof(mwd_callbacks), offsetof(mwd_callbacks, allocate),
      offsetof(mwd_callbacks, submit), offsetof(mwd_callbacks, submit_queue),
      sizeof(mwd_context_info), sizeof(mwd_allocation), sizeof(mwd_reference),
      sizeof(mwd_device_create_info), sizeof(mwd_submit_info), MWD_STYPE_SUPPORT_V2,
      MWD_STYPE_SUBMIT, MWD_STYPE_NATIVE_SURFACE_SUPPORT_V2, MWD_STYPE_NATIVE_SURFACE_DEVICE_V2,
      sizeof(mwd_native_surface_device_info), offsetof(mwd_native_surface_device_info, flags),
      MWD_SUPPORT_NATIVE_SURFACE, MWD_ALLOCATION_NATIVE_SURFACE, MWD_NATIVE_SURFACE_REFERENCE,
      MWD_STYPE_NATIVE_PRESENT_SUPPORT_V2, MWD_SUPPORT_NATIVE_PRESENT};
   std::memcpy(out, values, sizeof(values));
}
static int32_t MWD_CALL submit(void *owner, uint32_t fence, const void *stream,
      uint32_t size, const mwd_reference *refs, uint32_t count) {
   return owner == (void *)0x1234 && fence == 0xaabbccdd && stream == (void *)0x5678 &&
      size == 8 && count == 1 && refs->token == (void *)0x7777 && refs->offset == 16 &&
      refs->length == 32 && refs->flags == 4 ? 0 : -1;
}
extern "C" void engine_callbacks(void *out) {
   mwd_callbacks cb{};
   cb.magic = MWD_RUNTIME_MAGIC; cb.version = MWD_RUNTIME_ABI_VERSION; cb.size = sizeof(cb);
   cb.context = [](void *, mwd_context_info *) -> int32_t { return 0; };
   cb.allocate = [](void *owner, uint64_t size, uint64_t alignment, uint64_t address,
      uint32_t flags, mwd_allocation *out) -> int32_t {
      if (owner != (void *)0x1234 || alignment != 0x10000) return -1;
      out->address = address; out->size = size; out->flags = flags; return 0;
   };
   cb.retain = [](void *, void *, mwd_allocation *) -> int32_t { return 0; };
   cb.release = cb.unmap = cb.queue_retain = cb.queue_release = [](void *, void *) -> int32_t { return 0; };
   cb.map = [](void *, void *, void **, uint32_t *) -> int32_t { return 0; };
   cb.submit = submit;
   cb.completed = [](void *, uint32_t *) -> int32_t { return 0; };
   cb.status = [](void *) -> int32_t { return 0; };
   cb.submit_queue = [](void *owner, void *queue, uint32_t fence, const void *stream,
         uint32_t size, const mwd_reference *refs, uint32_t count) -> int32_t {
      return queue == (void *)0x9999 ? submit(owner, fence, stream, size, refs, count) : -1;
   };
   std::memcpy(out, &cb, sizeof(cb));
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--engine-header', type=Path, required=True)
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    engine = args.engine_header.resolve()
    if engine.name != 'mesa_wddm_runtime.h' or not engine.is_file():
        parser.error('engine header must be the real mesa_wddm_runtime.h')
    here = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(prefix='turnip-dual-abi-') as output:
        out = Path(output)
        (out / 'engine.cpp').write_text(ENGINE)
        flags = ['-std=c++17', '-Wall', '-Wextra', '-Werror']
        if args.sanitize:
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        subprocess.run(['c++', *flags, '-I', str(engine.parent), '-c', str(out / 'engine.cpp'),
                        '-o', str(out / 'engine.o')], check=True)
        subprocess.run(['c++', *flags, '-I', str(here.parent), str(here / 'tu_wddm_dual_abi_test.cpp'),
                        str(out / 'engine.o'), '-o', str(out / 'fixture')], check=True)
        subprocess.run([str(out / 'fixture')], check=True, timeout=10)


if __name__ == '__main__':
    main()
