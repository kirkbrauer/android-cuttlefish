/*
 * libnl-3 compatible netlink message API for wmediumd on macOS.
 * See include/netlink/netlink.h for why this exists.
 *
 * Semantics (buffer sizing, padding, nesting, parse behaviour, return codes)
 * follow libnl 3's lib/msg.c, lib/attr.c and lib/genl/genl.c, so the bytes
 * wmediumd puts on the hwsim virtqueues are the same as on Linux.
 */
#include <netlink/netlink.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct nl_msg {
	struct nlmsghdr *nm_nlh;
	size_t nm_size;
	int nm_refcnt;
};

/* libnl defaults to one page per message */
static size_t default_msg_size;

static size_t get_default_msg_size(void)
{
	if (!default_msg_size)
		default_msg_size = (size_t)getpagesize();
	return default_msg_size;
}

/* ---- message sizes and headers ---------------------------------------- */

int nlmsg_size(int payload)
{
	return NLMSG_HDRLEN + payload;
}

int nlmsg_msg_size(int payload)
{
	return nlmsg_size(payload);
}

int nlmsg_total_size(int payload)
{
	return NLMSG_ALIGN(nlmsg_msg_size(payload));
}

int nlmsg_padlen(int payload)
{
	return nlmsg_total_size(payload) - nlmsg_msg_size(payload);
}

void *nlmsg_data(const struct nlmsghdr *nlh)
{
	return (unsigned char *)nlh + NLMSG_HDRLEN;
}

int nlmsg_datalen(const struct nlmsghdr *nlh)
{
	return nlh->nlmsg_len - NLMSG_HDRLEN;
}

void *nlmsg_tail(const struct nlmsghdr *nlh)
{
	return (unsigned char *)nlh + NLMSG_ALIGN(nlh->nlmsg_len);
}

struct nlattr *nlmsg_attrdata(const struct nlmsghdr *nlh, int hdrlen)
{
	unsigned char *data = nlmsg_data(nlh);

	return (struct nlattr *)(data + NLMSG_ALIGN(hdrlen));
}

int nlmsg_attrlen(const struct nlmsghdr *nlh, int hdrlen)
{
	return nlmsg_datalen(nlh) - NLMSG_ALIGN(hdrlen);
}

int nlmsg_valid_hdr(const struct nlmsghdr *nlh, int hdrlen)
{
	int s = nlmsg_msg_size(hdrlen);

	if (s < 0 || nlh->nlmsg_len < (unsigned)s)
		return 0;
	return 1;
}

int nlmsg_ok(const struct nlmsghdr *nlh, int remaining)
{
	return remaining >= (int)sizeof(struct nlmsghdr) &&
	       nlh->nlmsg_len >= sizeof(struct nlmsghdr) &&
	       nlh->nlmsg_len <= (unsigned)remaining;
}

struct nlmsghdr *nlmsg_next(struct nlmsghdr *nlh, int *remaining)
{
	int totlen = NLMSG_ALIGN(nlh->nlmsg_len);

	*remaining -= totlen;
	return (struct nlmsghdr *)((unsigned char *)nlh + totlen);
}

/* ---- message objects --------------------------------------------------- */

static struct nl_msg *__nlmsg_alloc(size_t len)
{
	struct nl_msg *nm;

	if (len < sizeof(struct nlmsghdr))
		len = sizeof(struct nlmsghdr);

	nm = calloc(1, sizeof(*nm));
	if (!nm)
		return NULL;

	nm->nm_nlh = calloc(1, len);
	if (!nm->nm_nlh) {
		free(nm);
		return NULL;
	}

	nm->nm_refcnt = 1;
	nm->nm_size = len;
	nm->nm_nlh->nlmsg_len = nlmsg_total_size(0);
	return nm;
}

void nlmsg_set_default_size(size_t max)
{
	size_t s = nlmsg_total_size(0);

	if (max < s)
		max = s;
	default_msg_size = max;
}

struct nl_msg *nlmsg_alloc(void)
{
	return __nlmsg_alloc(get_default_msg_size());
}

struct nl_msg *nlmsg_alloc_size(size_t max)
{
	return __nlmsg_alloc(max);
}

struct nl_msg *nlmsg_inherit(struct nlmsghdr *hdr)
{
	struct nl_msg *nm = nlmsg_alloc();

	if (nm && hdr) {
		struct nlmsghdr *new = nm->nm_nlh;

		new->nlmsg_type = hdr->nlmsg_type;
		new->nlmsg_flags = hdr->nlmsg_flags;
		new->nlmsg_seq = hdr->nlmsg_seq;
		new->nlmsg_pid = hdr->nlmsg_pid;
	}
	return nm;
}

struct nl_msg *nlmsg_convert(struct nlmsghdr *hdr)
{
	struct nl_msg *nm = __nlmsg_alloc(NLMSG_ALIGN(hdr->nlmsg_len));

	if (!nm)
		return NULL;
	memcpy(nm->nm_nlh, hdr, hdr->nlmsg_len);
	return nm;
}

void *nlmsg_reserve(struct nl_msg *n, size_t len, int pad)
{
	char *buf = (char *)n->nm_nlh;
	size_t nlmsg_len = n->nm_nlh->nlmsg_len;
	size_t tlen;

	if (len > n->nm_size)
		return NULL;

	tlen = pad ? ((len + (pad - 1)) & ~(pad - 1)) : len;

	if ((tlen + nlmsg_len) > n->nm_size)
		return NULL;

	buf += nlmsg_len;
	n->nm_nlh->nlmsg_len += tlen;

	if (tlen > len)
		memset(buf + len, 0, tlen - len);

	return buf;
}

int nlmsg_append(struct nl_msg *n, void *data, size_t len, int pad)
{
	void *tmp = nlmsg_reserve(n, len, pad);

	if (!tmp)
		return -NLE_NOMEM;
	memcpy(tmp, data, len);
	return 0;
}

struct nlmsghdr *nlmsg_put(struct nl_msg *n, uint32_t pid, uint32_t seq,
			   int type, int payload, int flags)
{
	struct nlmsghdr *nlh = n->nm_nlh;

	if (nlh->nlmsg_len < NLMSG_HDRLEN)
		abort();

	nlh->nlmsg_type = type;
	nlh->nlmsg_flags = flags;
	nlh->nlmsg_pid = pid;
	nlh->nlmsg_seq = seq;

	if (payload > 0 && !nlmsg_reserve(n, payload, NLMSG_ALIGNTO))
		return NULL;

	return nlh;
}

struct nlmsghdr *nlmsg_hdr(struct nl_msg *n)
{
	return n->nm_nlh;
}

void nlmsg_get(struct nl_msg *n)
{
	n->nm_refcnt++;
}

void nlmsg_free(struct nl_msg *n)
{
	if (!n)
		return;

	n->nm_refcnt--;
	if (n->nm_refcnt < 0)
		abort();
	if (n->nm_refcnt <= 0) {
		free(n->nm_nlh);
		free(n);
	}
}

/* ---- attributes -------------------------------------------------------- */

int nla_attr_size(int payload)
{
	return NLA_HDRLEN + payload;
}

int nla_total_size(int payload)
{
	return NLA_ALIGN(nla_attr_size(payload));
}

int nla_padlen(int payload)
{
	return nla_total_size(payload) - nla_attr_size(payload);
}

int nla_type(const struct nlattr *nla)
{
	return nla->nla_type & NLA_TYPE_MASK;
}

void *nla_data(const struct nlattr *nla)
{
	return (char *)nla + NLA_HDRLEN;
}

int nla_len(const struct nlattr *nla)
{
	return nla->nla_len - NLA_HDRLEN;
}

int nla_ok(const struct nlattr *nla, int remaining)
{
	return remaining >= (int)sizeof(*nla) &&
	       nla->nla_len >= sizeof(*nla) &&
	       nla->nla_len <= remaining;
}

struct nlattr *nla_next(const struct nlattr *nla, int *remaining)
{
	int totlen = NLA_ALIGN(nla->nla_len);

	*remaining -= totlen;
	return (struct nlattr *)((char *)nla + totlen);
}

static const uint16_t nla_attr_minlen[NLA_TYPE_MAX + 1] = {
	[NLA_U8] = sizeof(uint8_t),
	[NLA_U16] = sizeof(uint16_t),
	[NLA_U32] = sizeof(uint32_t),
	[NLA_U64] = sizeof(uint64_t),
	[NLA_STRING] = 1,
	[NLA_FLAG] = 0,
};

static int validate_nla(const struct nlattr *nla, int maxtype,
			const struct nla_policy *policy)
{
	const struct nla_policy *pt;
	unsigned int minlen = 0;
	int type = nla_type(nla);

	if (type < 0 || type > maxtype)
		return 0;

	pt = &policy[type];
	if (pt->type > NLA_TYPE_MAX)
		abort();

	if (pt->minlen)
		minlen = pt->minlen;
	else if (pt->type != NLA_UNSPEC)
		minlen = nla_attr_minlen[pt->type];

	if ((unsigned int)nla_len(nla) < minlen)
		return -NLE_RANGE;

	if (pt->maxlen && nla_len(nla) > pt->maxlen)
		return -NLE_RANGE;

	if (pt->type == NLA_STRING) {
		const char *data = nla_data(nla);

		if (data[nla_len(nla) - 1] != '\0')
			return -NLE_INVAL;
	}

	return 0;
}

int nla_parse(struct nlattr *tb[], int maxtype, struct nlattr *head, int len,
	      const struct nla_policy *policy)
{
	struct nlattr *nla;
	int rem, err;

	memset(tb, 0, sizeof(struct nlattr *) * (maxtype + 1));

	nla_for_each_attr(nla, head, len, rem) {
		int type = nla_type(nla);

		if (type > maxtype)
			continue;

		if (policy) {
			err = validate_nla(nla, maxtype, policy);
			if (err < 0)
				return err;
		}

		/* like libnl, a repeated attribute replaces the earlier one */
		tb[type] = nla;
	}

	return 0;
}

int nla_validate(const struct nlattr *head, int len, int maxtype,
		 const struct nla_policy *policy)
{
	const struct nlattr *nla;
	int rem, err;

	nla_for_each_attr(nla, head, len, rem) {
		err = validate_nla(nla, maxtype, policy);
		if (err < 0)
			return err;
	}
	return 0;
}

struct nlattr *nla_find(const struct nlattr *head, int len, int attrtype)
{
	const struct nlattr *nla;
	int rem;

	nla_for_each_attr(nla, head, len, rem)
		if (nla_type(nla) == attrtype)
			return (struct nlattr *)nla;

	return NULL;
}

int nla_parse_nested(struct nlattr *tb[], int maxtype, struct nlattr *nla,
		     const struct nla_policy *policy)
{
	return nla_parse(tb, maxtype, nla_data(nla), nla_len(nla), policy);
}

struct nlattr *nla_reserve(struct nl_msg *msg, int attrtype, int attrlen)
{
	struct nlattr *nla;
	size_t tlen;

	if (attrlen < 0)
		return NULL;

	tlen = NLMSG_ALIGN(msg->nm_nlh->nlmsg_len) + nla_total_size(attrlen);
	if (tlen > msg->nm_size || tlen > UINT32_MAX)
		return NULL;

	nla = (struct nlattr *)nlmsg_tail(msg->nm_nlh);
	nla->nla_type = attrtype;
	nla->nla_len = nla_attr_size(attrlen);

	if (attrlen)
		memset((unsigned char *)nla + nla->nla_len, 0,
		       nla_padlen(attrlen));
	msg->nm_nlh->nlmsg_len = tlen;

	return nla;
}

int nla_put(struct nl_msg *msg, int attrtype, int datalen, const void *data)
{
	struct nlattr *nla = nla_reserve(msg, attrtype, datalen);

	if (!nla)
		return datalen < 0 ? -NLE_INVAL : -NLE_NOMEM;

	if (datalen > 0)
		memcpy(nla_data(nla), data, datalen);

	return 0;
}

int nla_put_data(struct nl_msg *msg, int attrtype, const void *data,
		 size_t len)
{
	if (len > INT_MAX)
		return -NLE_INVAL;
	return nla_put(msg, attrtype, (int)len, data);
}

#define NLA_PUT_TYPE(name, type)					\
int nla_put_##name(struct nl_msg *msg, int attrtype, type value)	\
{									\
	return nla_put(msg, attrtype, sizeof(type), &value);		\
}

NLA_PUT_TYPE(s8, int8_t)
NLA_PUT_TYPE(u8, uint8_t)
NLA_PUT_TYPE(s16, int16_t)
NLA_PUT_TYPE(u16, uint16_t)
NLA_PUT_TYPE(s32, int32_t)
NLA_PUT_TYPE(u32, uint32_t)
NLA_PUT_TYPE(s64, int64_t)
NLA_PUT_TYPE(u64, uint64_t)

int nla_put_string(struct nl_msg *msg, int attrtype, const char *str)
{
	return nla_put(msg, attrtype, strlen(str) + 1, str);
}

int nla_put_flag(struct nl_msg *msg, int attrtype)
{
	return nla_put(msg, attrtype, 0, NULL);
}

/*
 * libnl dereferences the payload directly for <= 32-bit values and copies
 * 64-bit ones only if the attribute is long enough; memcpy keeps that
 * without relying on the payload being aligned.
 */
#define NLA_GET_TYPE(name, type)					\
type nla_get_##name(const struct nlattr *nla)				\
{									\
	type v = 0;							\
	memcpy(&v, nla_data(nla), sizeof(v));				\
	return v;							\
}

NLA_GET_TYPE(s8, int8_t)
NLA_GET_TYPE(u8, uint8_t)
NLA_GET_TYPE(s16, int16_t)
NLA_GET_TYPE(u16, uint16_t)
NLA_GET_TYPE(s32, int32_t)
NLA_GET_TYPE(u32, uint32_t)

int64_t nla_get_s64(const struct nlattr *nla)
{
	int64_t v = 0;

	if (nla && nla_len(nla) >= (int)sizeof(v))
		memcpy(&v, nla_data(nla), sizeof(v));
	return v;
}

uint64_t nla_get_u64(const struct nlattr *nla)
{
	uint64_t v = 0;

	if (nla && nla_len(nla) >= (int)sizeof(v))
		memcpy(&v, nla_data(nla), sizeof(v));
	return v;
}

char *nla_get_string(const struct nlattr *nla)
{
	return (char *)nla_data(nla);
}

int nla_get_flag(const struct nlattr *nla)
{
	return !!nla;
}

struct nlattr *nla_nest_start(struct nl_msg *msg, int attrtype)
{
	struct nlattr *start = (struct nlattr *)nlmsg_tail(msg->nm_nlh);

	if (nla_put(msg, NLA_F_NESTED | attrtype, 0, NULL) < 0)
		return NULL;

	return start;
}

void nla_nest_cancel(struct nl_msg *msg, const struct nlattr *attr)
{
	ssize_t len;

	if (!attr)
		return;

	len = (char *)nlmsg_tail(msg->nm_nlh) - (char *)attr;
	if (len < 0)
		abort();
	if (len > 0) {
		msg->nm_nlh->nlmsg_len -= len;
		memset(nlmsg_tail(msg->nm_nlh), 0, len);
	}
}

int nla_nest_end(struct nl_msg *msg, struct nlattr *start)
{
	size_t pad, len;

	len = (char *)nlmsg_tail(msg->nm_nlh) - (char *)start;

	if (len > USHRT_MAX || len == NLA_HDRLEN) {
		/* oversized or empty nest: trim the attribute header again */
		nla_nest_cancel(msg, start);
		return len == NLA_HDRLEN ? 0 : -NLE_ATTRSIZE;
	}

	start->nla_len = len;

	pad = NLMSG_ALIGN(msg->nm_nlh->nlmsg_len) - msg->nm_nlh->nlmsg_len;
	if (pad > 0 && !nlmsg_reserve(msg, pad, 0))
		abort();

	return 0;
}

/* ---- generic netlink --------------------------------------------------- */

void *genlmsg_put(struct nl_msg *msg, uint32_t port, uint32_t seq, int family,
		  int hdrlen, int flags, uint8_t cmd, uint8_t version)
{
	struct nlmsghdr *nlh;
	struct genlmsghdr hdr = {
		.cmd = cmd,
		.version = version,
	};

	nlh = nlmsg_put(msg, port, seq, family, GENL_HDRLEN + hdrlen, flags);
	if (!nlh)
		return NULL;

	memcpy(nlmsg_data(nlh), &hdr, sizeof(hdr));
	return (char *)nlmsg_data(nlh) + GENL_HDRLEN;
}

struct genlmsghdr *genlmsg_hdr(struct nlmsghdr *nlh)
{
	return nlmsg_data(nlh);
}

int genlmsg_len(const struct genlmsghdr *gnlh)
{
	const struct nlmsghdr *nlh;

	nlh = (const struct nlmsghdr *)((const unsigned char *)gnlh -
					 NLMSG_HDRLEN);
	return nlh->nlmsg_len - GENL_HDRLEN - NLMSG_HDRLEN;
}

int genlmsg_valid_hdr(struct nlmsghdr *nlh, int hdrlen)
{
	struct genlmsghdr *ghdr;
	int l;

	if (!nlmsg_valid_hdr(nlh, GENL_HDRLEN))
		return 0;

	ghdr = nlmsg_data(nlh);
	l = genlmsg_len(ghdr);
	if (l < 0 || (unsigned)l < NLMSG_ALIGN(hdrlen))
		return 0;

	return 1;
}

void *genlmsg_data(const struct genlmsghdr *gnlh)
{
	return (unsigned char *)gnlh + GENL_HDRLEN;
}

void *genlmsg_user_hdr(const struct genlmsghdr *gnlh)
{
	return genlmsg_data(gnlh);
}

void *genlmsg_user_data(const struct genlmsghdr *gnlh, const int hdrlen)
{
	return (char *)genlmsg_user_hdr(gnlh) + NLMSG_ALIGN(hdrlen);
}

struct nlattr *genlmsg_attrdata(const struct genlmsghdr *gnlh, int hdrlen)
{
	return genlmsg_user_data(gnlh, hdrlen);
}

int genlmsg_attrlen(const struct genlmsghdr *gnlh, int hdrlen)
{
	return genlmsg_len(gnlh) - NLMSG_ALIGN(hdrlen);
}

int genlmsg_parse(struct nlmsghdr *nlh, int hdrlen, struct nlattr *tb[],
		  int maxtype, const struct nla_policy *policy)
{
	struct genlmsghdr *ghdr;

	if (!genlmsg_valid_hdr(nlh, hdrlen))
		return -NLE_MSG_TOOSHORT;

	ghdr = nlmsg_data(nlh);
	return nla_parse(tb, maxtype, genlmsg_attrdata(ghdr, hdrlen),
			 genlmsg_attrlen(ghdr, hdrlen), policy);
}

/* ---- netlink sockets: not available on this platform ------------------- */

struct nl_cb *nl_cb_alloc(enum nl_cb_kind kind)
{
	(void)kind;
	return NULL;
}

void nl_cb_put(struct nl_cb *cb)
{
	(void)cb;
}

int nl_cb_set(struct nl_cb *cb, enum nl_cb_type type, enum nl_cb_kind kind,
	      nl_recvmsg_msg_cb_t func, void *arg)
{
	(void)cb; (void)type; (void)kind; (void)func; (void)arg;
	return -NLE_OPNOTSUPP;
}

int nl_cb_err(struct nl_cb *cb, enum nl_cb_kind kind, nl_recvmsg_err_cb_t func,
	      void *arg)
{
	(void)cb; (void)kind; (void)func; (void)arg;
	return -NLE_OPNOTSUPP;
}

struct nl_sock *nl_socket_alloc(void)
{
	return NULL;
}

struct nl_sock *nl_socket_alloc_cb(struct nl_cb *cb)
{
	(void)cb;
	return NULL;
}

void nl_socket_free(struct nl_sock *sk)
{
	(void)sk;
}

int nl_socket_get_fd(const struct nl_sock *sk)
{
	(void)sk;
	return -1;
}

int genl_connect(struct nl_sock *sk)
{
	(void)sk;
	return -NLE_OPNOTSUPP;
}

int genl_ctrl_resolve(struct nl_sock *sk, const char *name)
{
	(void)sk; (void)name;
	return -NLE_OPNOTSUPP;
}

int nl_send_auto(struct nl_sock *sk, struct nl_msg *msg)
{
	(void)sk; (void)msg;
	return -NLE_OPNOTSUPP;
}

int nl_send_auto_complete(struct nl_sock *sk, struct nl_msg *msg)
{
	return nl_send_auto(sk, msg);
}

int nl_recvmsgs_default(struct nl_sock *sk)
{
	(void)sk;
	return -NLE_OPNOTSUPP;
}

const char *nl_geterror(int error)
{
	switch (error < 0 ? -error : error) {
	case NLE_SUCCESS:
		return "Success";
	case NLE_NOMEM:
		return "Out of memory";
	case NLE_INVAL:
		return "Invalid input data or parameter";
	case NLE_RANGE:
		return "Input data out of range";
	case NLE_OPNOTSUPP:
		return "Operation not supported";
	case NLE_MSG_TOOSHORT:
		return "Message too short";
	case NLE_ATTRSIZE:
		return "Attribute max length exceeded";
	default:
		return "Unspecific failure";
	}
}
