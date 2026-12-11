/* Connects a guest socket to Leopard's DNS-SD daemon path and sends the
 * browse request a Leopard DNSServiceBrowse client serializes. With the host
 * Bonjour bridge enabled this reaches the Mac's mDNSResponder; without it the
 * path stays isolated inside the guest system root and the connect fails. */

#include "rt.h"

s32 sys_call(u32 number, u32 a, u32 b, u32 c);

struct sockaddr_un_guest {
  u8 sun_len;
  u8 sun_family;
  char sun_path[104];
};

static void put_path(struct sockaddr_un_guest* addr, const char* path) {
  u32 n = 0;
  while (path[n] && n + 1 < sizeof addr->sun_path) {
    addr->sun_path[n] = path[n];
    n++;
  }
  addr->sun_path[n] = 0;
  addr->sun_len = (u8)(2 + n + 1);
  addr->sun_family = 1;  /* AF_UNIX */
}

static void put32be(u8* at, u32 value) {
  at[0] = (u8)(value >> 24);
  at[1] = (u8)(value >> 16);
  at[2] = (u8)(value >> 8);
  at[3] = (u8)value;
}

static u32 get32be(const u8* at) {
  return ((u32)at[0] << 24) | ((u32)at[1] << 16) | ((u32)at[2] << 8) | at[3];
}

static int write_all(s32 fd, const u8* data, u32 length) {
  u32 done = 0;
  while (done < length) {
    const s32 written = sys_write(fd, data + done, length - done);
    if (written <= 0) return -1;
    done += (u32)written;
  }
  return 0;
}

static int read_all(s32 fd, u8* data, u32 length) {
  u32 done = 0;
  while (done < length) {
    const s32 got = sys_call(3, (u32)fd, (u32)(data + done), length - done);  /* read */
    if (got <= 0) return -1;
    done += (u32)got;
  }
  return 0;
}

static u32 browse_request(u8* out) {
  static const char regtype[] = "_services._dns-sd._udp";
  static const char domain[] = "local";
  const u32 body = 8 + sizeof regtype + sizeof domain;
  u8* p = out;

  put32be(p, 1);  p += 4;       /* DNS-SD IPC version */
  put32be(p, body);  p += 4;
  put32be(p, 0);  p += 4;       /* IPC flags */
  put32be(p, 6);  p += 4;       /* browse_request */
  put32be(p, 0);  p += 4;       /* 64-bit client context */
  put32be(p, 0);  p += 4;
  put32be(p, 0);  p += 4;       /* record index */

  put32be(p, 0);  p += 4;       /* browse flags */
  put32be(p, 0);  p += 4;       /* interface index: any */
  for (u32 i = 0; i < sizeof regtype; i++) *p++ = (u8)regtype[i];
  for (u32 i = 0; i < sizeof domain; i++) *p++ = (u8)domain[i];
  return (u32)(p - out);
}

int test_main(int argc, char** argv, char** envp) {
  (void)argc;
  (void)argv;
  (void)envp;

  const s32 fd = sys_call(97, 1, 1, 0);  /* socket(AF_UNIX, SOCK_STREAM, 0) */
  if (fd < 0) {
    put_str("socket error = ");
    put_dec(fd);
    put_str("\n");
    return 1;
  }

  struct sockaddr_un_guest addr = {0};
  put_path(&addr, "/var/run/mDNSResponder");
  const s32 connected = sys_call(98, (u32)fd, (u32)&addr, sizeof addr);  /* connect */
  if (connected < 0) {
    put_str("connect error = ");
    put_dec(connected);
    put_str("\n");
    return 1;
  }

  u8 request[128];
  const u32 length = browse_request(request);
  u8 error_bytes[4];
  if (write_all(fd, request, length) != 0 || read_all(fd, error_bytes, sizeof error_bytes) != 0) {
    put_str("DNS-SD IPC exchange failed\n");
    return 1;
  }
  const u32 error = get32be(error_bytes);
  if (error != 0) {
    put_str("browse error = ");
    put_dec((s32)error);
    put_str("\n");
    return 1;
  }

  put_str("mDNSResponder browse accepted\n");
  sys_call(6, (u32)fd, 0, 0);  /* close */
  return 0;
}
