/**
 * @file peer_server.h
 * @brief Peer side of the peer-to-peer protocol: answers GET requests from
 *        other users with RGT OK / NOK / ERR.
 *
 * One request per connection: accept, read GET, reply, close.
 * The server is single-threaded, so while a file is being sent, stdin and
 * other peers wait.
 */

#ifndef PEER_SERVER_H
#define PEER_SERVER_H

/**
 * @brief Opens the TCP listening socket on the peer port, on every local
 *        address (0.0.0.0), with SO_REUSEADDR.
 *
 * Called once at startup. Errors are printed (perror / gai_strerror).
 *
 * @param port  Peer port, as a string.
 *
 * @return The listening socket, or -1 on error. The caller must close() it
 *         at exit.
 */
int peer_server_open(const char *port);

/**
 * @brief Serves one peer: accepts a connection, reads "GET filename\n" and
 *        replies with the file (RGT OK), RGT NOK or RGT ERR.
 *
 * Meant to be called when select() reports @p listen_fd as readable, so
 * accept() does not block. Send and receive timeouts are set on the accepted
 * socket, so a silent peer can't freeze the program for more than
 * TCP_TIMEOUT_SEC per read or write.
 *
 * Never fails from the caller's point of view: every error is handled here,
 * and the accepted socket and the file are always closed before returning.
 * @p listen_fd is never closed.
 *
 * @param listen_fd  Listening socket returned by peer_server_open().
 */
void peer_server_handle(int listen_fd);

#endif /* PEER_SERVER_H */