# TurboDB Redis

TurboDB Redis is a pure C, incremental RESP client built on
`Salts::CFlow`. It does not depend on TurboNet or expose coroutine/socket
types. C++ consumers use the same C headers or header-only wrappers supplied by
their application.

## Public layers

- `redis_io.h`: shared native CFlow backend and per-Publisher admission runtime.
- `redis_cflow.h`: one connection plus single-reply or top-level array streams.
- `redis_pool.h`: fixed-capacity scheduler-affine connection pool.
- `redis_cluster.h`: `CLUSTER SLOTS` discovery and CRC16 slot routing.
- `redis_sentinel.h`: Sentinel master discovery and bounded master pool.
- `redis_reply.h`: owned RESP values and server-error classification.

All `*_next()` data-plane calls are nonblocking state-machine steps. A `WAIT`
result carries the exact `cflow_waitable` to arm in a CFlow run. The default
hostname resolver and `redis_io_runtime_wait_idle()` are synchronous
control-plane helpers; do not call them on a latency-sensitive scheduler
thread.

Each connection owns one sequential `cflow_publisher_from_io_actor()` adapter.
Its downstream demand is one native CONNECT/SEND/RECV completion at a time;
the runtime owns a bounded bridge Actor and serial Executor in front of the
shared native backend, assigns backend-wide request identities, and bounds
attached Publishers.

The sequential CFlow Publisher may emit an authoritative native completion
before its outer Actor acknowledges and releases the operation descriptor.
The bridge has already drained the native backend before delivering the
completion; the outer descriptor itself remains borrowed. TEDIS stages the
next native operation in one separate fixed descriptor and transfers it only
from the existing prepare callback after ACK. Runtime admission is acquired
in prepare and released exactly once in the Actor release callback, including
cancel/rejected Actor admission. The same original Publisher WAIT handles
the ACK and next completion, without retrying a command, another queue,
worker, or runtime-wide idle wait on the data path.

## Standalone command

```c
#include <redis_cflow.h>
#include <core/error.h>

#include <stdint.h>

int ping(redis_io_runtime *runtime) {
  const char *argv[] = {"PING"};
  redis_cflow_connection connection = {0};
  redis_cflow_open_config open = {
      runtime, "127.0.0.1", 6379u, 8u, 8u * 1024u * 1024u, 4096u,
      8u * 1024u * 1024u, 16u * 1024u, UINT64_C(5000000000)};
  redis_cflow_stream stream = {0};
  redis_cflow_connect_step connected;
  redis_cflow_stream_step step;
  int status = redis_cflow_connection_open(&connection, &open);
  if (status != SALTS_OK) return status;

  do {
    connected = redis_cflow_connection_connect_next(&connection);
    if (connected.kind == REDIS_CFLOW_CONNECT_WAIT) {
      status = redis_io_runtime_wait_idle(runtime, UINT64_C(5000000000));
      if (status != SALTS_OK) goto cleanup_connection;
    }
  } while (connected.kind == REDIS_CFLOW_CONNECT_WAIT);
  if (connected.kind == REDIS_CFLOW_CONNECT_ERROR) {
    status = connected.status;
    goto cleanup_connection;
  }
  status = redis_cflow_command_open(&connection, 1, argv, NULL, 64u * 1024u,
                                    &stream);
  if (status != SALTS_OK) goto cleanup_connection;
  do {
    step = redis_cflow_stream_next(&stream);
    if (step.kind == REDIS_CFLOW_STREAM_WAIT) {
      status = redis_io_runtime_wait_idle(runtime, UINT64_C(5000000000));
      if (status != SALTS_OK) goto cleanup_stream;
    }
  } while (step.kind == REDIS_CFLOW_STREAM_WAIT);
  if (step.kind == REDIS_CFLOW_STREAM_ITEM) {
    redis_reply_free(step.item);
    status = SALTS_OK;
  } else {
    redis_reply_free(step.item);
    status = step.status;
  }

cleanup_stream:
  (void)redis_cflow_stream_destroy(&stream);
cleanup_connection:
  (void)redis_cflow_connection_destroy(&connection);
  return status;
}
```

The blocking example advances only after `redis_io_runtime_wait_idle()`. In a
reactive driver, a wake callback schedules the next step instead of calling it
inline. If a connection, pool, Cluster, or Sentinel connect step reports
`ERROR` with `SALTS_EBUSY`, its phase is preserved: retry after the current
wake/driver callback returns. Other `ERROR` statuses are terminal.

## Pool, Cluster, and Sentinel ownership

The pool owns a fixed array of connections. A successful
`redis_pool_command_open()` transfers one slot lease to `redis_pool_stream`.
The lease is returned only after `DONE`/`ERROR` or explicit destroy. Saturation
returns `SALTS_ENOBUFS`; there is no hidden queue or overflow allocation.
After a transport failure or cancellation, destroy the terminal command stream
and drive `redis_pool_connect_next()` again to rebuild invalid slots in place.

`redis_cluster_connect_next()` queries `CLUSTER SLOTS`, requires complete slot
coverage, and connects one bounded pool per discovered primary. Commands use
`redis_cluster_command_open()` with an explicit routing key. The topology is an
immutable startup snapshot: `MOVED`/`ASK` remain visible server errors, and a
topology change is applied by closing, destroying, and initializing a new
cluster facade.

`redis_sentinel_connect_next()` queries
`SENTINEL get-master-addr-by-name`, closes the discovery connection, and then
connects the bounded master pool. It queries the first configured Sentinel and
does not subscribe to failover events; rediscovery uses a new Sentinel facade.
Commands use `redis_sentinel_command_open()`.

These objects and their streams are scheduler-affine. Stop admission, destroy
all command streams, close the facade, then destroy it. `close()` returns
`SALTS_EBUSY` while a pool lease is still active.

## Error and reply semantics

- `ITEM` transfers an owned `redis_reply_t`; call `redis_reply_free()` once.
- RESP server errors produce `ERROR` with `outcome == REDIS_COMMAND_REPLIED`, a
  classified `server_error`, and the owned error reply in `item`.
- Partial send, incomplete reply, cancellation, protocol failure, capacity
  exhaustion, and shutdown remain distinguishable.
- `max_command_bytes` bounds the encoded outbound command; oversize commands
  fail before allocation. `max_buffer_bytes` independently bounds incremental
  reply buffering.
- RESP parsing preserves the top-level header cursor, nested frame stack, and
  byte offset across network fragments; incomplete replies are not reparsed
  from the beginning.
- Cancelling an incomplete command makes its connection non-reusable.

## Build dependency

Link `TurboDB::Redis`. Its public first-party dependencies are
`Salts::Core` and `CMeta::CFlow`; `find_package(TurboNet)` is not
required.


## Stream consumer-group receipts

`redis_stream_group.h` owns the Redis Stream consumer side of the ordered
outbox contract. It is intentionally typed: downstream code receives an owned
receipt with a stable Stream ID and copied field/value views, never a
`redis_reply_t`.

V1 is compatible with the Redis 7.x baseline used by CI:

- new delivery uses `XREADGROUP GROUP ... COUNT ... STREAMS <key> >`;
- stale recovery uses bounded `XAUTOCLAIM ... COUNT ...`;
- claimed delivery count is qualified with exact-ID `XPENDING`;
- settlement uses `XACK <key> <group> <exact-id>`;
- deleted/trimmed pending IDs reported by Redis 7+ `XAUTOCLAIM` become
  `REDIS_STREAM_GROUP_RECEIPT_DATA_LOSS`.

One owner consumes exactly one Stream key. This is also the Cluster contract:
every command is routed by that same key, so V1 has no second Redis key that
could form a cross-slot command. Multi-stream reads are deliberately outside
this API rather than normalized with fallback behavior.

The caller must declare a retention policy before the first command.
`PRESERVE_PENDING` means operations must not trim/delete unacknowledged
entries; a DATA_LOSS receipt is then an operational contract violation.
`ALLOW_PENDING_LOSS` makes that loss an accepted deployment possibility, but
it is still surfaced explicitly and is never treated as acknowledged.

The owner can bind a direct connection, pool, Cluster, or Sentinel facade.
Reconnect/failover is explicit: finish or cancel the in-flight command, repair
or rediscover the transport, then call `redis_stream_group_rebind()`.
Outstanding receipt identity and copied payload remain owned by the group and
therefore survive that transport change. Retrying/releasing a receipt leaves
it pending; only explicit ACK settles it.

Per-operation record, RESP-reply, and copied-payload budgets are hard bounds.
Zero budget performs no Redis command. A record whose copied fields exceed the
payload/field budget is returned as an identity-only `PAYLOAD_LIMIT` receipt
so the already-created pending entry is never hidden from the caller.
