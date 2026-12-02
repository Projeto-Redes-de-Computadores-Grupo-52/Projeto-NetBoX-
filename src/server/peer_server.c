/* peer_server.c
 * Peer side of the peer-to-peer protocol (GET / RGT) over TCP.
 *
 * Other users connect to our peerport and ask for a file we published.
 * We answer with:
 *   RGT OK Fsize Fdata\n   the file exists and can be sent
 *   RGT NOK\n              the request is valid but we can't provide the file
 *   RGT ERR\n              the request itself is malformed
 *
 * Functions:
 *   - peer_server_open():   called once, returns the listening socket
 *   - peer_server_handle(): called from the select() loop when a peer is waiting,
 *                           serves exactly one request and closes the connection
 */

#include <string.h>     // memset, strlen, strncmp
#include <sys/types.h>  // ssize_t
#include <sys/socket.h> // socket, setsockopt, bind, listen, accept
#include <netdb.h>      // getaddrinfo, gai_strerror, struct addrinfo
#include <sys/time.h>   // struct timeval
#include <sys/stat.h>   // stat, S_ISREG
#include <fcntl.h>      // open, O_RDONLY
#include <stdio.h>      // perror, fprintf, snprintf
#include <unistd.h>     // read, close

#include "server/peer_server.h"
#include "common/config.h"     // BACKLOG_SIZE, BUF_SIZE, FSIZE_MAX, TCP_TIMEOUT_SEC
#include "common/io.h"         // io_write_all, io_read_line
#include "common/validation.h" // check_filename

int peer_server_open(const char *port){
    struct addrinfo hints;  // IPv4, TCP, passive
    struct addrinfo *res;   // resolved address info
    int fd;                 // listening socket

    memset(&hints, 0, sizeof(hints));   // unset fields set to 0
    hints.ai_family = AF_INET;          // IPv4
    hints.ai_socktype = SOCK_STREAM;    // TCP
    hints.ai_flags = AI_PASSIVE;        // with NULL host: any local address (0.0.0.0)

    // getaddrinfo error code comes in the return value
    int err = getaddrinfo(NULL, port, &hints, &res);
    if (err != 0){
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(err));
        return -1;
    }

    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd == -1) {
        perror("socket");
        freeaddrinfo(res); // free res
        return -1;
    }

    // after the program exits the port can stay in TIME_WAIT for a while;
    // without this a quick restart fails in bind() with "Address already in use".
    // must be set before bind()
    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == -1){
        perror("setsockopt");
        freeaddrinfo(res); // free res
        close(fd);
        return -1;
    }

    // claim the peerport; fails if another program is already using it
    if(bind(fd, res->ai_addr, res->ai_addrlen) == -1){
        perror("bind");
        freeaddrinfo(res); // free res
        close(fd);
        return -1;
    }

    freeaddrinfo(res);  // not needed once bound

    // from here the TCP handshake is done on its own and queues
    // finished connections until we accept() them
    if (listen(fd, BACKLOG_SIZE) == -1){
        perror("listen");
        close(fd);
        return -1;
    }

    return fd;
}

void peer_server_handle(int listen_fd){
    struct timeval tv;      // timeout value
    int fd;                 // connected socket for this peer (from accept), not the listening one
    char line[BUF_SIZE];    // request line, later reused as the buffer for file chunks

    ssize_t total;          // bytes in the request line, then header length, then bytes of file sent

    // select() only calls when a connection is already queued, so this doesn't block
    fd = accept(listen_fd, NULL, NULL);
    if (fd == -1){
        perror("accept");
        return;
    }

    // the program has a single thread: a peer that connects and then stops
    // sending or reading would freeze the prompt and every other peer.
    // SO_RCVTIMEO covers read(), SO_SNDTIMEO covers write()
    tv.tv_sec = TCP_TIMEOUT_SEC;
    tv.tv_usec = 0;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == -1 || setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == -1){
        perror("setsockopt");
        close(fd);
        return;
    }

    const char *msg_err = "RGT ERR\n";
    total = io_read_line(fd, line, sizeof(line));
    if (total == -1){
        // -1 can mean timeout, peer closed, or a line too long / without '\n'.
        // we can't tell which, so we always try to send ERR and ignore the result:
        // if the peer is still there it gets the answer,
        // if it's gone the write just fails.
        // the same applies to every (void) send below
        (void)io_write_all(fd, msg_err, strlen(msg_err));
        close(fd);
        return;
    }

    // on success io_read_line guarantees the last byte is '\n'
    line[total-1] = '\0';

    // exact check: the spec says items are
    // separated by a single space. check_filename rejects spaces, so giving it
    // everything after "GET " also catches double spaces and extra tokens
    if(strncmp("GET ", line, 4) != 0){
        (void)io_write_all(fd, msg_err, strlen(msg_err));
        close(fd);
        return;
    }

    if(check_filename(line + 4) == 0){
        (void)io_write_all(fd, msg_err, strlen(msg_err));
        close(fd);
        return;
    }

    // from here the request is valid, so any failure means NOK (we can't provide the file)
    const char *msg_nok = "RGT NOK\n";
    struct stat st; // existence, type and size of the requested file

    // files are looked up in the current directory, same as publish.
    // stat must come first: if it fails st is not filled in
    if (stat(line + 4, &st) == -1 || !S_ISREG(st.st_mode) || st.st_size > FSIZE_MAX) {
        (void)io_write_all(fd, msg_nok, strlen(msg_nok));
        close(fd);
        return;
    }

    int fd_r;   // the file being sent

    // open before sending OK: once the header is out we can't change the answer
    fd_r = open(line + 4, O_RDONLY);
    if (fd_r == -1){
        (void)io_write_all(fd, msg_nok, strlen(msg_nok));
        close(fd);
        return;
    }

    // from here two descriptors are open, every exit closes both

    // "RGT OK " (7) + at most 8 digits + " " (1) + '\0' (1) = 17
    char msg_ok[17];
    // (int) is safe, the size was already checked against FSIZE_MAX.
    // no '\n' here: the data follows the space and '\n' comes after the data
    total = snprintf(msg_ok, sizeof(msg_ok), "RGT OK %d ", (int)st.st_size);
    if (io_write_all(fd, msg_ok, total) != 0){
        close(fd);
        close(fd_r);
        return;
    }

    ssize_t r;          // bytes read by one read() call
    size_t want = sizeof(line); // bytes asked from read(), recalculated every pass
    total = 0;

    // send exactly the Fsize we promised, even if the file changes meanwhile:
    // each read asks for at most what is still owed, so a file that grew
    // never sends extra bytes. line no longer holds the filename after this
    while(total < st.st_size){
        want = sizeof(line) < (size_t)(st.st_size - total) ? sizeof(line) : (size_t)(st.st_size - total);
        r = read(fd_r, line, want);

        // 0 means the file shrank, -1 is a read error. either way we can't
        // keep the promise, so close without the final '\n': the receiver
        // sees the connection end right away instead of waiting for its timeout
        if (r <= 0){
            close(fd_r);
            close(fd);
            return;
        }

        // r is the only valid length here, the data may be binary (no strlen)
        if (io_write_all(fd, line, r) != 0){
            close(fd);
            close(fd_r);
            return;
        }

        total += r;
    }

    // every message ends with '\n', after the file data
    if (io_write_all(fd, "\n", 1) != 0){
        close(fd);
        close(fd_r);
        return;
    }

    close(fd);
    close(fd_r);
    return;
}