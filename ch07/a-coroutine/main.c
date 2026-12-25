#include <asm-generic/errno-base.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>

// sockets
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

// tcp start
typedef struct tcp_conn {
    int raw_fd;
    struct sockaddr_in addr;
} tcp_conn;

void tcp_conn_init(tcp_conn *conn) {
    int raw_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (raw_fd < 1) {
        printf("tcp_conn_init error: %s\n", strerror(errno));
        return;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET; addr.sin_port = htons(8080);
    if ((inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr)) < 0) {
        printf("inet_pton error: %s\n", strerror(errno));
        exit(1);
    }

    conn->raw_fd = raw_fd;
    conn->addr   = addr;
}

void tcp_conn_cleanup(tcp_conn *conn) {
    int n = close(conn->raw_fd);
    if (n < 0) {
        printf("close error: %s\n", strerror(errno));
        return;
    }
}

void tcp_conn_set_nonblocking(tcp_conn *conn) {
    int flags = fcntl(conn->raw_fd, F_GETFL, 0);
    if (flags < 0) {
        printf("fcntl error: %s\n", strerror(errno));
        return;
    }

    int n = fcntl(conn->raw_fd, F_SETFL, flags | O_NONBLOCK);
    if (n < 0) {
        printf("fcntl error: %s\n", strerror(errno));
        return;
    }
}

int tcp_conn_connect(tcp_conn *conn) {
    return connect(conn->raw_fd, (struct sockaddr*)&conn->addr, sizeof(conn->addr)) < 0 && errno != EINPROGRESS;
}

int tcp_conn_send(tcp_conn *conn, const char * const req) {
    return send(conn->raw_fd, req, strlen(req), 0) < 0 && errno != EAGAIN && errno != EWOULDBLOCK;
}
// tcp end
// futures and get http future
typedef struct future future;
typedef enum {
    READY,
    NOT_READY,
} poll_state;
typedef future *(*poll_t)(future*);
struct future {
    poll_t     poll;
    poll_state state;
    //union { TODO: If error we access errorno or somthing instead.
    //};
};

typedef struct http_get_future {
    future      fut; // oop
    tcp_conn    stream;
    const char *path;
    char        buff[1024];
} http_get_future;

void http_get_future_write_req(http_get_future *http, const char * const req);

http_get_future *http_get_future_poll(http_get_future *fut) {
    if (fut->stream.raw_fd == 0) {
        printf("FIRST POLL - START OPERATION\n");
        char req[76];
        sprintf(req, "GET %s HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n", fut->path);
        http_get_future_write_req(fut, req);

        fut->fut.state = NOT_READY;
        return fut;
    }

    int nr = 0;
     while (1) { // exusting edge trigger, we need to read until EAGAIN.
        nr = recv(fut->stream.raw_fd, fut->buff, 1024, 0);
        if (nr > 0) {
            //printf("RECEIVED: Event { %zu }\n", token);
            //printf("%.*s\n---------------------\n", nr, buf);
            continue;
        }
        if (nr == 0)  { fut->fut.state = READY; return fut;  }
        if (errno == EAGAIN || errno == EWOULDBLOCK) { fut->fut.state = NOT_READY; return fut; };
        if (errno == EINTR) { continue; };

        printf("recv error: %s\n", strerror(errno));
    }
}

void http_get_future_init(http_get_future *http, const char * const path) {
    http->stream   = (tcp_conn){0};
    http->path     = path;
    http->fut.poll = (poll_t)http_get_future_poll;
}

void http_get_future_write_req(http_get_future *http, const char * const req) {
    tcp_conn conn;
    tcp_conn_init(&conn);
    if (tcp_conn_connect(&conn)) {
        printf("conn error: %s\n", strerror(errno));
        exit(1);
    }
    tcp_conn_set_nonblocking(&conn);

    tcp_conn_send(&conn, req);
    http->stream = conn;
}
// end futures and get http future
typedef enum state_t {
    START,
    WAIT1,
    WAIT2,
    RESOLVED,
} state_t;

typedef struct corotuine {
    future fut;
    state_t state;
    http_get_future http_get;
} corotuine;

corotuine *corotuine_poll(corotuine *fut) {
    while (1) {
        switch (fut->state) {
        case START: {
            printf("Program stated\n");
            http_get_future_init(&fut->http_get, "/600/HelloWorld1");
            fut->state = WAIT1;
        } break;
        case WAIT1: {
            switch ( ( (http_get_future* )(fut->http_get.fut.poll((future*)&fut->http_get)) )->fut.state ) {
            case READY: {
                printf("%s \n", fut->http_get.buff);
                tcp_conn_cleanup(&fut->http_get.stream);
                http_get_future_init(&fut->http_get, "/400/HelloWorld2");
                fut->state = WAIT2;
            } break;
            case NOT_READY: {
                fut->fut.state = NOT_READY;
                return fut;
            } break;
            }
        } break;
        case WAIT2: {
            switch ( ( (http_get_future* )(fut->http_get.fut.poll((future*)&fut->http_get)) )->fut.state )  {
            case READY: {
                printf("%s \n", fut->http_get.buff);
                tcp_conn_cleanup(&fut->http_get.stream);
                fut->state = RESOLVED;
                fut->fut.state = READY;
                return fut;
            } break;
            case NOT_READY: {
                fut->fut.state = NOT_READY;
                return fut;
            } break;
            }
        } break;
        case RESOLVED: {
            printf("Polled RESOLVED future!\n");
            exit(1);
        } break;
        }
    }
}
int main () {
    corotuine cor = { .state = START, .fut.poll = (poll_t)corotuine_poll };
    while (1) {
        switch ( ( (corotuine *)( cor.fut.poll( (future *)&cor ) ) )->fut.state ) {
        case READY: return 0;
        case NOT_READY: {
            printf("Schedule another task.\n");
        } break;
        }
        // sleep for 100ms
        usleep(100000);
    }
    return 0;
}
