/* host-tests image only: a Linux stand-in for the BSD/QNX <net/if_dl.h>
 * the receivers use. Linux has no AF_LINK; the host tests substitute their
 * own getifaddrs entries, so only the shape matters. The family is the
 * first two bytes, as in the Linux struct sockaddr. */
#ifndef HOST_TESTS_NET_IF_DL_H
#define HOST_TESTS_NET_IF_DL_H
#include <sys/socket.h>
#ifndef AF_LINK
#define AF_LINK 18
#endif
struct sockaddr_dl {
    sa_family_t sdl_family;
    unsigned char sdl_len;
    unsigned char sdl_type;
    unsigned short sdl_index;
    unsigned char sdl_nlen, sdl_alen, sdl_slen;
    char sdl_data[46];
};
#define LLADDR(s) ((char *)((s)->sdl_data + (s)->sdl_nlen))
#endif
