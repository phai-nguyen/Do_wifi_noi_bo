#ifndef LINK_H
#define LINK_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ll_cancel ll_cancel;
typedef struct { uint64_t bytes; double seconds, mbps, min_full_second_mbps, max_gap_ms; uint32_t full_seconds; } ll_flow;
typedef struct { double rtt_min_ms, rtt_avg_ms, rtt_p95_ms, rtt_max_ms, jitter_ms; ll_flow upload, download; } ll_result;
ll_cancel *ll_cancel_new(void);
void ll_cancel_set(ll_cancel *c);
void ll_cancel_free(ll_cancel *c);
int ll_listener(uint16_t port, char *err, size_t cap);
void ll_close(int fd);
// Returns 1 for completed session, 0 for cancellation, -1 for a failed session.
int ll_serve_once(int listener, uint32_t pin, ll_cancel *c, ll_result *out, char *err, size_t cap);
int ll_client(const char *host, uint16_t port, uint32_t pin, uint32_t seconds, ll_cancel *c, ll_result *out, char *err, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
