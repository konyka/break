#ifndef BREAK_NET_MESSAGE_H
#define BREAK_NET_MESSAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakNetMessageView {
    uint16_t message_id;
    uint16_t protocol_version;
    uint32_t sequence;
    const void *data;
    size_t size;
    /* 0 = uncorrelated. Carried on the wire by the envelope correlation
     * extension. Last member: positional initializers list it last. */
    uint64_t correlation_id;
} BreakNetMessageView;

#ifndef BREAK_NET_MAX_PAYLOAD_SIZE
#define BREAK_NET_MAX_PAYLOAD_SIZE (64u * 1024u)
#endif

typedef struct BreakNetOwnedMessage {
    uint16_t message_id;
    uint16_t protocol_version;
    uint32_t sequence;
    void *data;
    size_t size;
    uint64_t correlation_id; /* 0 = uncorrelated */
} BreakNetOwnedMessage;

typedef enum BreakNetMessageResult {
    BREAK_NET_MESSAGE_OK = 0,
    BREAK_NET_MESSAGE_INVALID,
    BREAK_NET_MESSAGE_OVER_LIMIT,
    BREAK_NET_MESSAGE_OUT_OF_MEMORY
} BreakNetMessageResult;

/* Sets correlation_id to 0; assign view->correlation_id afterwards to
 * correlate the message. */
BreakNetMessageResult break_net_message_view_init(
    BreakNetMessageView *view,
    uint16_t message_id,
    uint16_t protocol_version,
    uint32_t sequence,
    const void *data,
    size_t size);

BreakNetMessageResult break_net_message_copy(
    BreakNetOwnedMessage *owned,
    const BreakNetMessageView *view);

/* Zeroes the payload copy, then frees it. Every payload is wiped, not only
 * secret ones: the copy layer does not know which messages carry keys
 * (ENROLL codes, ENROLL_RESULT PSKs), and inbound payloads are released by
 * hosts through break_net_event_release. */
void break_net_message_release(BreakNetOwnedMessage *owned);
#ifdef BREAK_NET_TESTING
/* Test-only: called by release with each payload just before it is freed,
 * on the releasing thread. NULL removes it. Process-wide. */
typedef void (*BreakNetMessageFreeHook)(const void *data, size_t size);
void break_net_message_set_free_hook_for_test(BreakNetMessageFreeHook hook);
#endif

#ifdef __cplusplus
}
#endif

#endif /* BREAK_NET_MESSAGE_H */
