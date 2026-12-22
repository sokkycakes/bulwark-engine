/* Bulwark engine - HTTP downloads on a worker thread each. http:// URLs
 * are fetched with a small HTTP/1.1 client of our own (redirects, chunked
 * bodies, the http_proxy setting); https:// ones need the system's libcurl,
 * loaded when first wanted, since TLS is out of the engine's scope.
 * ISC licence, see LICENSE. */
#include "http.h"
#include "../common/common.h"

#include "../common/sys_dl.h"
#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

struct http_s {
	char url[1024];
	char *savepath; /* NULL: keep the body in memory */
	pthread_t thread;
	volatile int state; /* HTTP_RUNNING, HTTP_DONE, HTTP_FAILED */
	volatile bool cancel;
	volatile size_t got, total;
	int code;
	char error[256];
	strbuf_t body;
	FILE *f;
	/* HTTP_Request: NULL method for a plain download */
	char *method, *ctype, *headers;
	char *reqbody;
	size_t reqlen;
};

/* --- the body sink -------------------------------------------------------- */

static bool sink(http_t *h, const void *data, size_t len)
{
	if (h->cancel)
		return false;
	if (h->f) {
		if (fwrite(data, 1, len, h->f) != len) {
			snprintf(h->error, sizeof(h->error), "can't write %s", h->savepath);
			return false;
		}
	} else {
		SB_Append(&h->body, data, len);
	}
	h->got += len;
	return true;
}

/* --- libcurl, when it's there ---------------------------------------------------- */

/* the few entry points used, by their documented values */
#define BW_CURLOPT_WRITEDATA 10001
#define BW_CURLOPT_URL 10002
#define BW_CURLOPT_USERAGENT 10018
#define BW_CURLOPT_ERRORBUFFER 10010
#define BW_CURLOPT_WRITEFUNCTION 20011
#define BW_CURLOPT_FOLLOWLOCATION 52
#define BW_CURLOPT_NOSIGNAL 99
#define BW_CURLOPT_XFERINFOFUNCTION 20219
#define BW_CURLOPT_XFERINFODATA 10057
#define BW_CURLOPT_NOPROGRESS 43
#define BW_CURLOPT_POSTFIELDS 10015
#define BW_CURLOPT_HTTPHEADER 10023
#define BW_CURLOPT_CUSTOMREQUEST 10036
#define BW_CURLOPT_POSTFIELDSIZE_LARGE 30120
#define BW_CURLINFO_RESPONSE_CODE 0x200002
#define BW_CURL_GLOBAL_ALL 3

static struct {
	bool tried, ok;
	void *(*easy_init)(void);
	int (*easy_setopt)(void *, int, ...);
	int (*easy_perform)(void *);
	void (*easy_cleanup)(void *);
	int (*easy_getinfo)(void *, int, ...);
	const char *(*easy_strerror)(int);
	int (*global_init)(long);
	void *(*slist_append)(void *, const char *);
	void (*slist_free_all)(void *);
} curl;
static pthread_mutex_t curl_lock = PTHREAD_MUTEX_INITIALIZER;

static bool load_curl(void)
{
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl-gnutls.so.4", "libcurl.dylib",
	                                    "libcurl.4.dylib", "libcurl-x64.dll", "libcurl.dll", NULL};
	void *lib = NULL;
	pthread_mutex_lock(&curl_lock);
	if (curl.tried) {
		pthread_mutex_unlock(&curl_lock);
		return curl.ok;
	}
	curl.tried = true;
	for (int i = 0; names[i] && !lib; i++)
		lib = dlopen(names[i], RTLD_NOW);
	if (lib) {
		*(void **)&curl.easy_init = dlsym(lib, "curl_easy_init");
		*(void **)&curl.easy_setopt = dlsym(lib, "curl_easy_setopt");
		*(void **)&curl.easy_perform = dlsym(lib, "curl_easy_perform");
		*(void **)&curl.easy_cleanup = dlsym(lib, "curl_easy_cleanup");
		*(void **)&curl.easy_getinfo = dlsym(lib, "curl_easy_getinfo");
		*(void **)&curl.easy_strerror = dlsym(lib, "curl_easy_strerror");
		*(void **)&curl.global_init = dlsym(lib, "curl_global_init");
		*(void **)&curl.slist_append = dlsym(lib, "curl_slist_append");
		*(void **)&curl.slist_free_all = dlsym(lib, "curl_slist_free_all");
		curl.ok = curl.easy_init && curl.easy_setopt && curl.easy_perform && curl.easy_cleanup && curl.easy_getinfo &&
		          curl.global_init && curl.slist_append && curl.slist_free_all;
		if (curl.ok)
			curl.global_init(BW_CURL_GLOBAL_ALL);
	}
	pthread_mutex_unlock(&curl_lock);
	return curl.ok;
}

#ifdef __EMSCRIPTEN__
bool HTTP_HaveTLS(void) { return true; } /* the browser's */
#else
bool HTTP_HaveTLS(void) { return load_curl(); }
#endif

static size_t curl_write(char *data, size_t size, size_t n, void *ctx)
{
	return sink(ctx, data, size * n) ? size * n : 0;
}

static int curl_progress(void *ctx, int64_t dltotal, int64_t dlnow, int64_t ultotal, int64_t ulnow)
{
	http_t *h = ctx;
	(void)dlnow, (void)ultotal, (void)ulnow;
	if (dltotal > 0)
		h->total = (size_t)dltotal;
	return h->cancel;
}

static bool fetch_curl(http_t *h)
{
	char err[256] = "";
	void *c = curl.easy_init();
	void *hdrs = NULL;
	int rc;
	long code = 0;
	if (!c) {
		Str_Copy(h->error, "libcurl failed to start", sizeof(h->error));
		return false;
	}
	curl.easy_setopt(c, BW_CURLOPT_URL, h->url);
	curl.easy_setopt(c, BW_CURLOPT_WRITEFUNCTION, curl_write);
	curl.easy_setopt(c, BW_CURLOPT_WRITEDATA, h);
	curl.easy_setopt(c, BW_CURLOPT_FOLLOWLOCATION, h->method ? 0L : 1L);
	if (h->method) {
		char line[512];
		curl.easy_setopt(c, BW_CURLOPT_CUSTOMREQUEST, h->method);
		if (h->reqbody) {
			curl.easy_setopt(c, BW_CURLOPT_POSTFIELDS, h->reqbody);
			curl.easy_setopt(c, BW_CURLOPT_POSTFIELDSIZE_LARGE, (int64_t)h->reqlen);
			snprintf(line, sizeof(line), "Content-Type: %s", h->ctype);
			hdrs = curl.slist_append(hdrs, line);
		}
		/* one list entry per "Name: value" line */
		for (const char *l = h->headers; l && *l;) {
			size_t n = strcspn(l, "\r\n");
			if (n) {
				char *one = Mem_Alloc(n + 1);
				memcpy(one, l, n);
				hdrs = curl.slist_append(hdrs, one);
				Mem_Free(one);
			}
			l += n;
			l += strspn(l, "\r\n");
		}
		if (hdrs)
			curl.easy_setopt(c, BW_CURLOPT_HTTPHEADER, hdrs);
	}
	curl.easy_setopt(c, BW_CURLOPT_NOSIGNAL, 1L);
	curl.easy_setopt(c, BW_CURLOPT_USERAGENT, "Bulwark/" BULWARK_VERSION);
	curl.easy_setopt(c, BW_CURLOPT_ERRORBUFFER, err);
	curl.easy_setopt(c, BW_CURLOPT_NOPROGRESS, 0L);
	curl.easy_setopt(c, BW_CURLOPT_XFERINFOFUNCTION, curl_progress);
	curl.easy_setopt(c, BW_CURLOPT_XFERINFODATA, h);
	rc = curl.easy_perform(c);
	curl.easy_getinfo(c, BW_CURLINFO_RESPONSE_CODE, &code);
	curl.easy_cleanup(c);
	if (hdrs)
		curl.slist_free_all(hdrs);
	h->code = (int)code;
	if (rc) {
		if (!h->error[0])
			Str_Copy(h->error, err[0] ? err : curl.easy_strerror ? curl.easy_strerror(rc) : "transfer failed",
			         sizeof(h->error));
		return false;
	}
	return true;
}

/* --- plain HTTP -------------------------------------------------------------------- */

static bool split_url(const char *url, char *host, size_t hsize, int *port, char *path, size_t psize)
{
	const char *p = url, *slash, *colon;
	if (!strncasecmp(p, "http://", 7))
		p += 7;
	else
		return false;
	slash = strchr(p, '/');
	if (!slash)
		slash = p + strlen(p);
	Str_Copy(host, p, BW_MIN(hsize, (size_t)(slash - p) + 1));
	*port = 80;
	if ((colon = strchr(host, ':'))) {
		*port = atoi(colon + 1);
		host[colon - host] = 0;
	}
	Str_Copy(path, *slash ? slash : "/", psize);
	return host[0] != 0;
}

static int connect_to(const char *host, int port)
{
	struct addrinfo hints, *res, *ai;
	char portstr[16];
	int s = -1;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	snprintf(portstr, sizeof(portstr), "%d", port);
	if (getaddrinfo(host, portstr, &hints, &res))
		return -1;
	for (ai = res; ai && s < 0; ai = ai->ai_next) {
		s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (s >= 0 && connect(s, ai->ai_addr, ai->ai_addrlen) < 0) {
			close(s);
			s = -1;
		}
	}
	freeaddrinfo(res);
	return s;
}

static bool send_all(int s, const char *data, size_t len)
{
	while (len) {
		ssize_t n = send(s, data, len, MSG_NOSIGNAL);
		if (n <= 0)
			return false;
		data += n;
		len -= (size_t)n;
	}
	return true;
}

/* reads from s into buf until a blank line ends the headers; leftover body bytes stay in buf */
static bool read_headers(int s, strbuf_t *buf, size_t *headlen)
{
	char tmp[4096];
	for (;;) {
		char *end;
		ssize_t n;
		SB_Append(buf, "", 1);
		buf->len--;
		if ((end = strstr(buf->data, "\r\n\r\n"))) {
			*headlen = (size_t)(end - buf->data) + 4;
			return true;
		}
		if (buf->len > 65536 || (n = recv(s, tmp, sizeof(tmp), 0)) <= 0)
			return false;
		SB_Append(buf, tmp, (size_t)n);
	}
}

static const char *header_value(const char *head, const char *key, char *out, size_t size)
{
	size_t kl = strlen(key);
	out[0] = 0;
	for (const char *l = strstr(head, "\r\n"); l; l = strstr(l + 2, "\r\n")) {
		const char *v = l + 2;
		if (!strncasecmp(v, key, kl) && v[kl] == ':') {
			size_t n;
			v += kl + 1;
			while (*v == ' ')
				v++;
			n = strcspn(v, "\r\n");
			Str_Copy(out, v, BW_MIN(size, n + 1));
			return out;
		}
	}
	return NULL;
}

/* one request; *redirect gets a Location to follow */
static bool fetch_once(http_t *h, const char *url, char *redirect, size_t rsize)
{
	char host[256], path[1024], v[1024], proxyhost[256], proxypath[16];
	strbuf_t req = {0};
	const char *proxy = getenv("http_proxy");
	int port, s, pport;
	strbuf_t buf = {0};
	size_t headlen, at;
	bool chunked, ok = false;
	long long length = -1;
	redirect[0] = 0;
	if (!split_url(url, host, sizeof(host), &port, path, sizeof(path))) {
		snprintf(h->error, sizeof(h->error), "not an http:// address: %s", url);
		return false;
	}
	if (!proxy)
		proxy = getenv("HTTP_PROXY");
	if (proxy && proxy[0] && split_url(proxy, proxyhost, sizeof(proxyhost), &pport, proxypath, sizeof(proxypath)))
		s = connect_to(proxyhost, pport);
	else {
		proxy = NULL;
		s = connect_to(host, port);
	}
	if (s < 0) {
		snprintf(h->error, sizeof(h->error), "can't connect to %.200s", proxy ? proxy : host);
		return false;
	}
	SB_Printf(&req, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Bulwark/" BULWARK_VERSION "\r\nConnection: close\r\n",
	          h->method ? h->method : "GET", proxy ? url : path, host);
	if (h->headers)
		SB_AppendStr(&req, h->headers);
	if (h->reqbody)
		SB_Printf(&req, "Content-Type: %s\r\nContent-Length: %zu\r\n", h->ctype, h->reqlen);
	SB_AppendStr(&req, "\r\n");
	if (h->reqbody)
		SB_Append(&req, h->reqbody, h->reqlen);
	if (!send_all(s, req.data, req.len) || !read_headers(s, &buf, &headlen)) {
		snprintf(h->error, sizeof(h->error), "no answer from %.200s", host);
		goto done;
	}
	buf.data[headlen - 2] = 0;
	h->code = atoi(strchr(buf.data, ' ') ? strchr(buf.data, ' ') + 1 : "0");
	if (!h->method && h->code >= 300 && h->code < 400 && header_value(buf.data, "Location", v, sizeof(v))) {
		Str_Copy(redirect, v, rsize);
		ok = true;
		goto done;
	}
	if (h->code != 200 && !h->method) {
		snprintf(h->error, sizeof(h->error), "HTTP %d", h->code);
		goto done;
	}
	chunked = header_value(buf.data, "Transfer-Encoding", v, sizeof(v)) && strstr(v, "chunked");
	if (header_value(buf.data, "Content-Length", v, sizeof(v)))
		length = atoll(v);
	if (length >= 0)
		h->total = (size_t)length;
	/* the body: what came with the headers, then the rest */
	{
		strbuf_t body = {0};
		char tmp[16384];
		ssize_t n;
		SB_Append(&body, buf.data + headlen, buf.len - headlen);
		if (!chunked) {
			if (!sink(h, body.data, body.len)) {
				SB_Free(&body);
				goto done;
			}
			while ((length < 0 || (long long)h->got < length) && (n = recv(s, tmp, sizeof(tmp), 0)) > 0)
				if (!sink(h, tmp, (size_t)n)) {
					SB_Free(&body);
					goto done;
				}
			ok = length < 0 || (long long)h->got >= length;
			if (!ok)
				Str_Copy(h->error, "the connection closed early", sizeof(h->error));
			SB_Free(&body);
			goto done;
		}
		/* chunked: size line, data, CRLF ... a zero size ends it */
		at = 0;
		for (;;) {
			char *line_end;
			unsigned long size;
			SB_Append(&body, "", 1);
			body.len--;
			while (!(line_end = strstr(body.data + at, "\r\n"))) {
				if ((n = recv(s, tmp, sizeof(tmp), 0)) <= 0)
					break;
				SB_Append(&body, tmp, (size_t)n);
				SB_Append(&body, "", 1);
				body.len--;
			}
			if (!line_end)
				break;
			size = strtoul(body.data + at, NULL, 16);
			at = (size_t)(line_end - body.data) + 2;
			if (!size) {
				ok = true;
				break;
			}
			while (body.len - at < size + 2) {
				if ((n = recv(s, tmp, sizeof(tmp), 0)) <= 0)
					break;
				SB_Append(&body, tmp, (size_t)n);
			}
			if (body.len - at < size)
				break;
			if (!sink(h, body.data + at, size))
				break;
			at += size + 2;
			if (at > (1u << 20)) {
				memmove(body.data, body.data + at, body.len - at);
				body.len -= at;
				at = 0;
			}
		}
		if (!ok && !h->error[0])
			Str_Copy(h->error, "the connection closed early", sizeof(h->error));
		SB_Free(&body);
	}
done:
	SB_Free(&req);
	SB_Free(&buf);
	close(s);
	return ok;
}

static bool fetch_plain(http_t *h)
{
	char url[1024], next[1024];
	Str_Copy(url, h->url, sizeof(url));
	for (int hops = 0; hops < 8; hops++) {
		if (!fetch_once(h, url, next, sizeof(next)))
			return false;
		if (!next[0])
			return true;
		if (!strncasecmp(next, "https://", 8)) {
			/* sent on to TLS */
			Str_Copy(h->url, next, sizeof(h->url));
			if (!load_curl()) {
				Str_Copy(h->error, "the server sent us to https://, which needs libcurl", sizeof(h->error));
				return false;
			}
			return fetch_curl(h);
		}
		Str_Copy(url, next, sizeof(url));
	}
	Str_Copy(h->error, "too many redirects", sizeof(h->error));
	return false;
}

#ifdef __EMSCRIPTEN__
__attribute__((unused))
#endif
static void *worker(void *ctx)
{
	http_t *h = ctx;
	bool ok;
	if (h->savepath && !(h->f = fopen(h->savepath, "wb"))) {
		snprintf(h->error, sizeof(h->error), "can't write %s", h->savepath);
		h->state = HTTP_FAILED;
		return NULL;
	}
	if (!strncasecmp(h->url, "https://", 8) || !strncasecmp(h->url, "ftp://", 6)) {
		if (!load_curl()) {
			Str_Copy(h->error, "https:// needs libcurl, which isn't installed", sizeof(h->error));
			ok = false;
		} else
			ok = fetch_curl(h);
	} else if (load_curl() && getenv("BW_HTTP_USE_CURL")) {
		ok = fetch_curl(h);
	} else {
		ok = fetch_plain(h);
	}
	if (h->f) {
		fclose(h->f);
		h->f = NULL;
		if (!ok)
			remove(h->savepath);
	}
	if (h->cancel && !h->error[0])
		Str_Copy(h->error, "cancelled", sizeof(h->error));
	h->state = ok && !h->cancel ? HTTP_DONE : HTTP_FAILED;
	return NULL;
}

#ifdef __EMSCRIPTEN__
/* --- the browser's fetch ----------------------------------------------------
 * A page can't open sockets, and has no threads to wait on them: requests go
 * through the browser's own fetch, http and https alike, and finish in the
 * page's event loop between frames. Other sites answer only when their CORS
 * headers allow this page. */
#include <emscripten/fetch.h>

typedef struct {
	emscripten_fetch_t *fetch;
	char **headers; /* name, value, ..., NULL */
} webreq_t;
static webreq_t *webreq(http_t *h) { return (webreq_t *)h->f; }

static void web_finish(emscripten_fetch_t *fetch, bool ok)
{
	http_t *h = fetch->userData;
	if (!h)
		return;
	h->code = fetch->status;
	if (ok && fetch->numBytes && !h->cancel) {
		if (h->savepath) {
			FILE *f = fopen(h->savepath, "wb");
			if (!f || fwrite(fetch->data, 1, (size_t)fetch->numBytes, f) != (size_t)fetch->numBytes) {
				snprintf(h->error, sizeof(h->error), "can't write %s", h->savepath);
				ok = false;
			}
			if (f)
				fclose(f);
		} else {
			SB_Append(&h->body, fetch->data, (size_t)fetch->numBytes);
		}
		h->got = (size_t)fetch->numBytes;
	}
	if (!ok && !h->error[0])
		snprintf(h->error, sizeof(h->error), fetch->status ? "HTTP %d" : "the browser refused the request (network or CORS)",
		         fetch->status);
	if (h->cancel && !h->error[0])
		Str_Copy(h->error, "cancelled", sizeof(h->error));
	/* like the desktop client, an answer with any status is a finished
	 * request; only a failed transfer fails */
	h->state = (ok || fetch->status) && !h->cancel && !(h->savepath && h->error[0]) ? HTTP_DONE : HTTP_FAILED;
	webreq(h)->fetch = NULL;
	emscripten_fetch_close(fetch);
}
static void web_ok(emscripten_fetch_t *fetch) { web_finish(fetch, true); }
static void web_fail(emscripten_fetch_t *fetch) { web_finish(fetch, false); }
static void web_progress(emscripten_fetch_t *fetch)
{
	http_t *h = fetch->userData;
	if (h) {
		h->got = (size_t)fetch->dataOffset + (size_t)fetch->numBytes;
		h->total = (size_t)fetch->totalBytes;
	}
}

static http_t *start(http_t *h)
{
	emscripten_fetch_attr_t attr;
	webreq_t *w = Mem_Alloc(sizeof(*w));
	int n = 0;
	h->f = (FILE *)w; /* the browser writes nothing as it goes: the file is written at the end */
	h->state = HTTP_RUNNING;
	emscripten_fetch_attr_init(&attr);
	Str_Copy(attr.requestMethod, h->method ? h->method : "GET", sizeof(attr.requestMethod));
	attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
	attr.onsuccess = web_ok;
	attr.onerror = web_fail;
	attr.onprogress = web_progress;
	attr.userData = h;
	/* "Name: value\r\n" lines, and the body's type */
	for (const char *l = h->headers; l && *l; n++)
		l = strchr(l, '\n') ? strchr(l, '\n') + 1 : l + strlen(l);
	w->headers = Mem_Alloc(sizeof(char *) * (size_t)(n * 2 + 3));
	n = 0;
	for (const char *l = h->headers; l && *l;) {
		const char *end = strchr(l, '\n') ? strchr(l, '\n') : l + strlen(l);
		const char *colon = memchr(l, ':', (size_t)(end - l));
		if (colon) {
			const char *v = colon + 1;
			const char *ve = end;
			while (v < ve && *v == ' ')
				v++;
			while (ve > v && (ve[-1] == '\r' || ve[-1] == ' '))
				ve--;
			w->headers[n] = Mem_Alloc((size_t)(colon - l) + 1);
			memcpy(w->headers[n], l, (size_t)(colon - l));
			w->headers[n++][colon - l] = 0;
			w->headers[n] = Mem_Alloc((size_t)(ve - v) + 1);
			memcpy(w->headers[n], v, (size_t)(ve - v));
			w->headers[n++][ve - v] = 0;
		}
		l = *end ? end + 1 : end;
	}
	if (h->reqbody) {
		w->headers[n++] = Mem_Strdup("Content-Type");
		w->headers[n++] = Mem_Strdup(h->ctype);
		attr.requestData = h->reqbody;
		attr.requestDataSize = h->reqlen;
	}
	w->headers[n] = NULL;
	attr.requestHeaders = (const char *const *)w->headers;
	w->fetch = emscripten_fetch(&attr, h->url);
	if (!w->fetch) {
		Str_Copy(h->error, "the browser couldn't start the request", sizeof(h->error));
		h->state = HTTP_FAILED;
	}
	return h;
}

static void web_free(http_t *h)
{
	webreq_t *w = webreq(h);
	if (!w)
		return;
	if (w->fetch) {
		w->fetch->userData = NULL;
		emscripten_fetch_close(w->fetch);
	}
	for (int i = 0; w->headers && w->headers[i]; i++)
		Mem_Free(w->headers[i]);
	Mem_Free(w->headers);
	Mem_Free(w);
	h->f = NULL;
}
#else
static http_t *start(http_t *h)
{
	h->state = HTTP_RUNNING;
	if (pthread_create(&h->thread, NULL, worker, h)) {
		Str_Copy(h->error, "can't start a download thread", sizeof(h->error));
		h->state = HTTP_FAILED;
		h->thread = 0;
	}
	return h;
}
#endif

http_t *HTTP_Get(const char *url, const char *savepath)
{
	http_t *h = Mem_Alloc(sizeof(*h));
	Str_Copy(h->url, url, sizeof(h->url));
	h->savepath = savepath ? Mem_Strdup(savepath) : NULL;
	return start(h);
}

http_t *HTTP_Request(const char *method, const char *url, const char *ctype, const void *body, size_t len,
                     const char *headers)
{
	http_t *h = Mem_Alloc(sizeof(*h));
	Str_Copy(h->url, url, sizeof(h->url));
	h->method = Mem_Strdup(method && *method ? method : "GET");
	h->ctype = Mem_Strdup(ctype && *ctype ? ctype : "application/octet-stream");
	h->headers = headers && *headers ? Mem_Strdup(headers) : NULL;
	if (body) {
		h->reqbody = Mem_Alloc(len + 1);
		memcpy(h->reqbody, body, len);
		h->reqlen = len;
	}
	return start(h);
}

int HTTP_State(const http_t *h) { return h->state; }
int HTTP_Code(const http_t *h) { return h->code; }
const char *HTTP_Error(const http_t *h) { return h->error; }
const char *HTTP_URL(const http_t *h) { return h->url; }

size_t HTTP_Progress(const http_t *h, size_t *total)
{
	if (total)
		*total = h->total;
	return h->got;
}

const char *HTTP_Body(const http_t *h, size_t *len)
{
	if (len)
		*len = h->body.len;
	return h->body.data ? h->body.data : "";
}

void HTTP_Cancel(http_t *h) { h->cancel = true; }

void HTTP_Free(http_t *h)
{
	if (!h)
		return;
	h->cancel = true;
#ifdef __EMSCRIPTEN__
	web_free(h);
#else
	if (h->thread)
		pthread_join(h->thread, NULL);
#endif
	SB_Free(&h->body);
	Mem_Free(h->savepath);
	Mem_Free(h->method);
	Mem_Free(h->ctype);
	Mem_Free(h->headers);
	Mem_Free(h->reqbody);
	Mem_Free(h);
}
