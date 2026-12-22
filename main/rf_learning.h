#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define RF_MAX_PULSES 128
#define RF_MIN_PULSES 20
#define RF_LEARN_MS 60000
#define RF_PAIR_MS 550
#define RF_QUIET_MS 900
#define RF_GAP_US 4500
typedef struct { uint16_t count; int16_t pulse[RF_MAX_PULSES]; } rf_frame_t;
typedef enum { RF_NONE=0, RF_RING, RF_LEARNED } rf_result_t;
typedef struct {
 rf_frame_t saved, candidate, pending;
 bool learning, candidate_valid, have_seen, burst_done, pair_valid;
 uint8_t learn_presses;
 uint64_t deadline, last_seen, pending_at;
 uint32_t valid_frames, matched_frames, rejected_frames;
} rf_engine_t;
typedef void (*rf_frame_cb)(const rf_frame_t *f,void *ctx);
bool nvt_rf_frame_valid(const rf_frame_t *f);
bool nvt_rf_match(const rf_frame_t *a,const rf_frame_t *b);
void nvt_rf_init(rf_engine_t *e,const rf_frame_t *saved);
void nvt_rf_begin(rf_engine_t *e,uint64_t now);
void nvt_rf_cancel(rf_engine_t *e);
void nvt_rf_tick(rf_engine_t *e,uint64_t now);
rf_result_t nvt_rf_feed(rf_engine_t *e,const rf_frame_t *f,uint64_t now);
size_t nvt_rf_split(const int32_t *p,size_t n,bool complete,rf_frame_cb cb,void *ctx);
