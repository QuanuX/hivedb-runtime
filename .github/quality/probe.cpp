// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#include <hivedb/write_plugin.h>
#include <cstdio>

// The negative cases must fail before a module initializer can run.
struct Initializer {
  Initializer() { std::fputs("fixture-initialized\n", stderr); }
};
const Initializer initialized;

static int32_t prepare(const hivedb_plugin_snapshot_v1 *s, void **context) {
  *context = nullptr;
  return s->count == 0 ? HIVEDB_PLUGIN_OK : HIVEDB_PLUGIN_ERROR;
}
static int32_t empty(void *context, const void *input, void *output) {
  (void)context;
  (void)input;
  (void)output;
  return HIVEDB_PLUGIN_EMPTY;
}
static void release(void *context) { (void)context; }
extern "C" HIVEDB_PLUGIN_EXPORT const hivedb_plugin_descriptor_v1 *hivedb_plugin_query_v1() {
  static const hivedb_plugin_descriptor_v1 d = {
      sizeof(d), HIVEDB_PLUGIN_ABI_V1, HIVEDB_PLUGIN_CORE_V010, HIVEDB_PLUGIN_READ_ONLY,
      HIVEDB_PLUGIN_D02, sizeof(hivedb_as_of_query_v1), sizeof(hivedb_plugin_tick_v1),
      0, HIVEDB_AS_OF_V1, "fixture", prepare, empty, release};
  return &d;
}

static int32_t admit(const hivedb_write_batch_v1 *batch) {
  return batch->count == 2 ? HIVEDB_ACCEPT_BATCH : HIVEDB_REJECT_BATCH;
}
extern "C" HIVEDB_PLUGIN_EXPORT const hivedb_write_descriptor_v1 *hivedb_write_query_v1() {
  static const hivedb_write_descriptor_v1 d = {
      sizeof(d), HIVEDB_WRITE_ABI_V1, HIVEDB_PLUGIN_CORE_V010, HIVEDB_PLUGIN_D02,
      sizeof(hivedb_write_batch_v1), sizeof(hivedb_plugin_tick_v1), {0, 0},
      HIVEDB_ADMISSION_V1, "fixture-policy", admit};
  return &d;
}
