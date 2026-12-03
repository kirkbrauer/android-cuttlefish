/*
 * libnl-3 compatible netlink *message* API for building wmediumd on macOS.
 *
 * wmediumd speaks the mac80211_hwsim generic netlink message format on every
 * transport: over a real netlink socket (netlink mode, Linux only), over the
 * hwsim virtio queues (vhost-user mode), and over its API socket. So even
 * without netlink sockets it needs libnl's message construction and parsing
 * (nlmsg_*, nla_*, genlmsg_*). libnl itself does not build on macOS (it is
 * Linux-only throughout: <byteswap.h>, AF_NETLINK, rtnetlink, ...), so this
 * provides that subset with the same semantics and wire format, implemented in
 * libnl_compat.c after libnl 3's lib/msg.c, lib/attr.c and lib/genl/genl.c.
 *
 * The netlink *socket* API (nl_socket_*, genl_connect, nl_send_auto, ...) is
 * declared so wmediumd's netlink-mode code compiles, but every call fails with
 * -NLE_OPNOTSUPP: there is no mac80211_hwsim to talk to on macOS, and wmediumd
 * refuses netlink mode there before any of it is reached.
 *
 * Only used on macOS; on Linux wmediumd links the real @libnl.
 */
#ifndef WMEDIUMD_DARWIN_NETLINK_NETLINK_H
#define WMEDIUMD_DARWIN_NETLINK_NETLINK_H

/* the system headers libnl's <netlink/netlink.h> pulls in; code relies on it */
#include <netdb.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>

#include <linux/netlink.h>
#include <linux/genetlink.h>

#ifdef __cplusplus
extern "C" {
#endif

/* <netlink/errno.h> (subset; values match libnl) */
#define NLE_SUCCESS		0
#define NLE_FAILURE		1
#define NLE_NOMEM		5
#define NLE_INVAL		7
#define NLE_RANGE		8
#define NLE_OPNOTSUPP		10
#define NLE_MSG_TOOSHORT	21
#define NLE_ATTRSIZE		34

/* <netlink/msg.h> */
#define NL_AUTO_PORT	0
#define NL_AUTO_PID	NL_AUTO_PORT
#define NL_AUTO_SEQ	0

/* <netlink/handlers.h> */
enum nl_cb_action {
	NL_OK,
	NL_SKIP,
	NL_STOP,
};

enum nl_cb_kind {
	NL_CB_DEFAULT,
	NL_CB_VERBOSE,
	NL_CB_DEBUG,
	NL_CB_CUSTOM,
	__NL_CB_KIND_MAX,
};

enum nl_cb_type {
	NL_CB_VALID,
	NL_CB_FINISH,
	NL_CB_OVERRUN,
	NL_CB_SKIPPED,
	NL_CB_ACK,
	NL_CB_MSG_IN,
	NL_CB_MSG_OUT,
	NL_CB_INVALID,
	NL_CB_SEQ_CHECK,
	NL_CB_SEND_ACK,
	NL_CB_DUMP_INTR,
	__NL_CB_TYPE_MAX,
};

struct nl_msg;
struct nl_sock;
struct nl_cb;

typedef int (*nl_recvmsg_msg_cb_t)(struct nl_msg *msg, void *arg);
typedef int (*nl_recvmsg_err_cb_t)(struct sockaddr_nl *nla,
				   struct nlmsgerr *nlerr, void *arg);

/* <netlink/attr.h> */
enum {
	NLA_UNSPEC,
	NLA_U8,
	NLA_U16,
	NLA_U32,
	NLA_U64,
	NLA_STRING,
	NLA_FLAG,
	NLA_MSECS,
	NLA_NESTED,
	NLA_NESTED_COMPAT,
	NLA_NUL_STRING,
	NLA_BINARY,
	NLA_S8,
	NLA_S16,
	NLA_S32,
	NLA_S64,
	__NLA_TYPE_MAX,
};

#define NLA_TYPE_MAX (__NLA_TYPE_MAX - 1)

struct nla_policy {
	uint16_t type;
	uint16_t minlen;
	uint16_t maxlen;
};

/* Message sizes and headers */
int nlmsg_size(int payload);
int nlmsg_msg_size(int payload);
int nlmsg_total_size(int payload);
int nlmsg_padlen(int payload);
void *nlmsg_data(const struct nlmsghdr *nlh);
int nlmsg_datalen(const struct nlmsghdr *nlh);
void *nlmsg_tail(const struct nlmsghdr *nlh);
struct nlattr *nlmsg_attrdata(const struct nlmsghdr *nlh, int hdrlen);
int nlmsg_attrlen(const struct nlmsghdr *nlh, int hdrlen);
int nlmsg_valid_hdr(const struct nlmsghdr *nlh, int hdrlen);
int nlmsg_ok(const struct nlmsghdr *nlh, int remaining);
struct nlmsghdr *nlmsg_next(struct nlmsghdr *nlh, int *remaining);

/* Message objects */
void nlmsg_set_default_size(size_t max);
struct nl_msg *nlmsg_alloc(void);
struct nl_msg *nlmsg_alloc_size(size_t max);
struct nl_msg *nlmsg_inherit(struct nlmsghdr *hdr);
struct nl_msg *nlmsg_convert(struct nlmsghdr *hdr);
void *nlmsg_reserve(struct nl_msg *n, size_t len, int pad);
int nlmsg_append(struct nl_msg *n, void *data, size_t len, int pad);
struct nlmsghdr *nlmsg_put(struct nl_msg *n, uint32_t pid, uint32_t seq,
			   int type, int payload, int flags);
struct nlmsghdr *nlmsg_hdr(struct nl_msg *n);
void nlmsg_get(struct nl_msg *n);
void nlmsg_free(struct nl_msg *n);

/* Attributes */
int nla_attr_size(int payload);
int nla_total_size(int payload);
int nla_padlen(int payload);
int nla_type(const struct nlattr *nla);
void *nla_data(const struct nlattr *nla);
int nla_len(const struct nlattr *nla);
int nla_ok(const struct nlattr *nla, int remaining);
struct nlattr *nla_next(const struct nlattr *nla, int *remaining);
int nla_parse(struct nlattr *tb[], int maxtype, struct nlattr *head, int len,
	      const struct nla_policy *policy);
int nla_validate(const struct nlattr *head, int len, int maxtype,
		 const struct nla_policy *policy);
struct nlattr *nla_find(const struct nlattr *head, int len, int attrtype);
int nla_parse_nested(struct nlattr *tb[], int maxtype, struct nlattr *nla,
		     const struct nla_policy *policy);

struct nlattr *nla_reserve(struct nl_msg *msg, int attrtype, int attrlen);
int nla_put(struct nl_msg *msg, int attrtype, int datalen, const void *data);
int nla_put_data(struct nl_msg *msg, int attrtype, const void *data,
		 size_t len);
int nla_put_s8(struct nl_msg *msg, int attrtype, int8_t value);
int nla_put_u8(struct nl_msg *msg, int attrtype, uint8_t value);
int nla_put_s16(struct nl_msg *msg, int attrtype, int16_t value);
int nla_put_u16(struct nl_msg *msg, int attrtype, uint16_t value);
int nla_put_s32(struct nl_msg *msg, int attrtype, int32_t value);
int nla_put_u32(struct nl_msg *msg, int attrtype, uint32_t value);
int nla_put_s64(struct nl_msg *msg, int attrtype, int64_t value);
int nla_put_u64(struct nl_msg *msg, int attrtype, uint64_t value);
int nla_put_string(struct nl_msg *msg, int attrtype, const char *str);
int nla_put_flag(struct nl_msg *msg, int attrtype);

int8_t nla_get_s8(const struct nlattr *nla);
uint8_t nla_get_u8(const struct nlattr *nla);
int16_t nla_get_s16(const struct nlattr *nla);
uint16_t nla_get_u16(const struct nlattr *nla);
int32_t nla_get_s32(const struct nlattr *nla);
uint32_t nla_get_u32(const struct nlattr *nla);
int64_t nla_get_s64(const struct nlattr *nla);
uint64_t nla_get_u64(const struct nlattr *nla);
char *nla_get_string(const struct nlattr *nla);
int nla_get_flag(const struct nlattr *nla);

struct nlattr *nla_nest_start(struct nl_msg *msg, int attrtype);
int nla_nest_end(struct nl_msg *msg, struct nlattr *start);
void nla_nest_cancel(struct nl_msg *msg, const struct nlattr *attr);

#define nla_for_each_attr(pos, head, len, rem) \
	for (pos = head, rem = len; \
	     nla_ok(pos, rem); \
	     pos = nla_next(pos, &(rem)))

#define nla_for_each_nested(pos, nla, rem) \
	for (pos = (struct nlattr *) nla_data(nla), rem = nla_len(nla); \
	     nla_ok(pos, rem); \
	     pos = nla_next(pos, &(rem)))

/* Generic netlink messages */
void *genlmsg_put(struct nl_msg *msg, uint32_t port, uint32_t seq, int family,
		  int hdrlen, int flags, uint8_t cmd, uint8_t version);
int genlmsg_valid_hdr(struct nlmsghdr *nlh, int hdrlen);
int genlmsg_parse(struct nlmsghdr *nlh, int hdrlen, struct nlattr *tb[],
		  int maxtype, const struct nla_policy *policy);
struct genlmsghdr *genlmsg_hdr(struct nlmsghdr *nlh);
int genlmsg_len(const struct genlmsghdr *gnlh);
void *genlmsg_user_hdr(const struct genlmsghdr *gnlh);
void *genlmsg_user_data(const struct genlmsghdr *gnlh, const int hdrlen);
void *genlmsg_data(const struct genlmsghdr *gnlh);
struct nlattr *genlmsg_attrdata(const struct genlmsghdr *gnlh, int hdrlen);
int genlmsg_attrlen(const struct genlmsghdr *gnlh, int hdrlen);

/* Netlink sockets: unavailable on this platform, every call fails. */
struct nl_cb *nl_cb_alloc(enum nl_cb_kind kind);
void nl_cb_put(struct nl_cb *cb);
int nl_cb_set(struct nl_cb *cb, enum nl_cb_type type, enum nl_cb_kind kind,
	      nl_recvmsg_msg_cb_t func, void *arg);
int nl_cb_err(struct nl_cb *cb, enum nl_cb_kind kind, nl_recvmsg_err_cb_t func,
	      void *arg);
struct nl_sock *nl_socket_alloc(void);
struct nl_sock *nl_socket_alloc_cb(struct nl_cb *cb);
void nl_socket_free(struct nl_sock *sk);
int nl_socket_get_fd(const struct nl_sock *sk);
int genl_connect(struct nl_sock *sk);
int genl_ctrl_resolve(struct nl_sock *sk, const char *name);
int nl_send_auto(struct nl_sock *sk, struct nl_msg *msg);
int nl_send_auto_complete(struct nl_sock *sk, struct nl_msg *msg);
int nl_recvmsgs_default(struct nl_sock *sk);
const char *nl_geterror(int error);

#ifdef __cplusplus
}
#endif

#endif /* WMEDIUMD_DARWIN_NETLINK_NETLINK_H */
