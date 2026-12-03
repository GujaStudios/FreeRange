# FreeRange/1

## Transport and discovery

Use one TCP connection per command over TLS 1.2 or later. The Android TLS key is held by Android Keystore. The desktop accepts the self-signed cert on first connection and checks that it stays the same during that desktop session. This does not independently verify the phone's identity. The default listener is IPv4 `0.0.0.0:45842`. Android lets the user configure its bind IP and port.

Optional discovery listens on UDP `45843`. Send exactly `FREERANGE_DISCOVER_V1` in ASCII to an IPv4 broadcast address. The phone replies by unicast to the sender with JSON such as `{"service":"FreeRange/1","port":45842}`. A specifically bound server includes a `host` IPv4 field. Otherwise use the datagram's source IPv4.

## Framing and connection

A control frame is a signed 32-bit big-endian length followed by that many UTF-8 JSON bytes. Requests are limited to 65,536 bytes and responses to 8 MiB. Responses have `ok: true` or `ok: false`. Errors add a stable `code` and a human-readable `message`.

```json
{"op":"connect"}
{"ok":true,"token":"<64 lowercase hex characters>"}
```

Once sharing starts, any client that can reach the companion may request the current sharing session token. Send it in every later command. The token associates requests with the active sharing session and expires when Android stops sharing. Version 0.1.1 uses this direct connection in place of the older pairing command.

## Commands

Every file path is absolute within the selected Android tree. Its virtual root is `/`. Use slash-separated literal Unicode names with no percent decoding. Empty segments, `.`, `..` and NUL are rejected. Limits are 256 segments and 16,384 UTF-16 code units.

| `op` | Request fields besides `op` and `token` | Success fields |
| --- | --- | --- |
| `list` | `path` to a directory | `root` is the directory's display name and `items` is an array of entries |
| `stat` | `path` | `item` is an entry |
| `mkdir` | `path` | `ok` alone. Existing directories succeed. Parent must exist. |
| `download` | `path` to a file | `size` followed by the download sequence |
| `upload` | `path`, decimal string `size`, boolean `replace` | `ok` followed by the upload sequence. Parent must exist. |

An entry holds `name`, `type` (`file` or `directory`), `size` (a decimal byte string, or `"-1"` for unknown or directory) and `modified` (a decimal Unix epoch milliseconds string, or `"0"` if unavailable). Folder listings are limited to 20,000 entries. File/folder collisions return a type error. There is no delete command.

## File streams

The byte stream uses signed 32-bit big-endian integers and chunks of up to 131,072 bytes. A client sends zero for a pause heartbeat and receives zero back. The desktop sends a heartbeat every four seconds while paused. When the client is expecting a chunk or acknowledgement, `-2` followed by an error control frame signals an application error. An I/O interruption may close the connection directly.

- **Download**. After initial success, the client sends a positive maximum byte count per chunk. The server replies with a positive length and its bytes, or `-1` followed by a final control frame at EOF. The client checks the announced length if known and commits its temporary output after the final success.
- **Upload**. After initial success, the client sends a positive length and its bytes. The server writes into a staging document and acknowledges the same length. The client sends `-1` with no payload when all bytes are acknowledged. The server verifies the expected size, publishes the staging document and sends the final control frame. An existing file with `replace: false` yields `exists`. For overwrite, direct storage publishes with a same-directory atomic move. With the Android picker backend, the companion temporarily renames the old file and attempts to restore it if publishing fails.

Disconnecting before the commit marker abandons the staged upload. After the marker, a disconnect may hide the actual outcome from the client. Refresh or use `stat` to check. Each completed file in a recursive transfer is independent of later files.

Typical error codes are `auth`, `exists`, `missing`, `name`, `path`, `permission`, `size`, `storage`, `type`, `limit` and `protocol`.
