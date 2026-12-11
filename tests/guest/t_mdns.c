/* Connects a guest socket to Leopard's DNS-SD daemon path. With the host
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

  put_str("mDNSResponder connect ok\n");
  sys_call(6, (u32)fd, 0, 0);  /* close */
  return 0;
}
