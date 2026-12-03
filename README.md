# NetBoX

Redes de Computadores 2026/2027 (LEIC-A) - Group 52

## Group members

| Name | IST number |
| ------ | ------------ |
| `Diogo Barata` | `95563` |
| `Gustavo Pereira` | `120727` |
| `Taha Ozsoy` | `113656` |

## Build

```bash
make          # builds the "user" executable in the current directory
make clean    # removes the executable
make debug    # builds with -g and sanitizers (development only)
```

Written in C (C11). Tested in the LT5 environment (gcc).

## Run

```bash
./user -m peerport [-n DSIP] [-p DSport]
```

| Flag | Required | Description |
| ------ | ---------- | ------------- |
| `-m peerport` | yes | TCP port where the application accepts requests from other users |
| `-n DSIP` | no | Directory Server IP. Default: `193.136.138.142` (outside LT5). Inside LT5 use `192.168.1.1` |
| `-p DSport` | no | DS port. Default: `59000` |

Example:

```bash
./user -m 58052 -n 193.136.138.142
```

## Commands

| Command | Description |
| --------- | ------------- |
| `login UID password` | Logs in; registers the user if new |
| `logout` | Ends the session |
| `unregister` | Deletes the user (also logs out) |
| `publish filename label` | Publishes a file from the current directory |
| `remove filename` | Removes one of the user's publications |
| `list` | Lists the known resources (max. 50) |
| `versions filename` | Lists who publishes the file (over TCP) |
| `get filename` | Downloads the file from a peer (over TCP) |
| `exit` | Quits (requires a prior logout) |

Notes:

- `list` and `versions` do not require login.
- Ctrl+C and Ctrl+D with an active session log out automatically.
- `get` downloads from another user's peer server. While the application waits for a command it also serves `GET` requests from other peers (see "Peer protocol").

## Code structure

```text
Makefile
README.md
src/
├── client/
│   ├── main.c             arguments, session, select() loop (keyboard + peer connections)
│   ├── commands.c/.h      one function per command (protocol + messages)
│   ├── display.c/.h       output formatting for list and versions
│   └── network/
│       ├── udp_client.c/.h   UDP communication with the DS
│       └── tcp_client.c/.h   TCP communication with the DS and with peers
├── server/
│   └── peer_server.c/.h   TCP peer server: answers GET requests
└── common/
    ├── config.h           constants (sizes, limits, timeouts, backlog)
    ├── validation.c/.h    UID, password, filename and label validation
    └── io.c/.h            complete read/write helpers on descriptors
```

## Peer protocol

Peers talk to each other over TCP, one request per connection:

| Direction | Message |
| --------- | ------- |
| Client to peer | `GET filename\n` |
| Peer to client | `RGT OK Fsize <Fsize bytes>` |
| Peer to client | `RGT NOK\n` (the file does not exist) |
| Peer to client | `RGT ERR\n` (malformed request) |

The client does not depend on a final `\n` after the file data (it accepts it, but does not require it).

## Implementation decisions

- **UDP:** socket created at startup and reused; 5 s timeout and up to 3 attempts per request (retransmission).
- **TCP:** one connection per request, with 5 s timeouts; reading until `\n` and writing are done in loops (partial read/write).
- `EINTR` is handled in blocking read and write calls.
- Fields are validated locally before sending; `publish` checks that the file exists.
- The session state (UID/password) is only stored or cleared when the DS confirms the operation.
- `SIGPIPE` is ignored; the application does not terminate on a network failure or unexpected reply, it informs the user.
- **Peer server:** listens on `-m peerport` (all local addresses, `SO_REUSEADDR`, backlog `BACKLOG_SIZE`). It serves files from the current directory, in blocks, and validates the filename before opening it.
- **select():** the main loop waits on stdin and on the listening socket, so the user can type commands while other peers download files.
- **get:** versions are fetched from the DS (`VRS`), the user picks a UID if there are several, the DS is asked for the peer address (`WHR`), and the file is downloaded to `filename.tmp` and renamed only after a complete transfer, so an existing file is never corrupted by a failed download.

## Testing

All tests were done manually (there are no automated tests), against the course DS and between two instances of the application on the same machine, each one in its own directory with its own peer port.

### DS commands (UDP/TCP)

- `login`, `logout`, `unregister`, `publish`, `remove`, `list` and `versions` against the DS.
- Wrong number of arguments, invalid fields, commands without a session, repeated `login`, and `remove` of a file published by someone else.
- Invalid start-up flags (missing `-m`, invalid port).
- Malformed and unexpected replies, handled without crashing.
- DS unreachable (`-n 10.255.255.1`): UDP requests are retried up to 3 times with a 5 s timeout each, and TCP requests (`versions`) time out after 5 s. The application reports the failure and stays usable.

### `get` and the peer server

- Normal download between two peers; the copy was compared with `cmp`.
- File deleted at the peer after publishing: the peer answers `RGT NOK`, the client reports it and leaves no `.tmp` file.
- Publisher offline: the client shows the versions and does not try to connect.
- File already present at the destination: it is only replaced after a complete transfer.
- Peer server queried with `nc` (`GET file`).
- Download of a larger file from a fake peer (`nc`), and failures during the transfer, which leave any existing file untouched.
- A connection closed in the middle of a transfer was reviewed in the code (the partial `.tmp` file is removed and the original is kept).

## Known limitations

- The UDP reply sender address is not checked against the DS.
- Retransmitting non-idempotent requests (`LOU`, `REM`, `UNR`) may return `NOK`/`NLG` if only the reply was lost.
- The TCP `connect` relies on `SO_SNDTIMEO` being honored.
- Availability can change during a `get`. The list from `versions` is a snapshot: between the listing, the choice of UID and the download, a peer may go offline or remove the file (time-of-check to time-of-use). This cannot be eliminated in a distributed system, so it is minimized and handled instead: the DS is asked again (`WHR`) right after the choice and right before connecting, the user is warned when choosing a version, and if the peer is no longer available the `get` fails with a clear message and leaves any existing file untouched.
- The application handles one thing at a time: while a command such as `get` is running (including the wait for the UID), or while a file is being sent to a peer, stdin and other peers wait.
- The peer address comes from the DS, which records the source IP of the login. Behind NAT, peers cannot reach each other (tested in LT5).
