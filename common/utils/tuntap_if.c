/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <linux/ipv6.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/if_link.h>

#include "tuntap_if.h"
#include "common/platform_constants.h"
#include "common/utils/LOG/log.h"
#include "common/utils/system.h"

// IFF_BACKPRESSURE (Linux 7.3): stop TX queue instead of dropping when full; defined for older headers, see ENABLE_TUN_BACKPRESSURE
#ifndef IFF_BACKPRESSURE
#define IFF_BACKPRESSURE 0x0080
#endif

int nas_sock_fd[MAX_MOBILES_PER_ENB * 2]; // Allocated for both LTE UE and NR UE.
int nas_sock_mbms_fd;

int tuntap_alloc(int flag, const char *dev)
{
  struct ifreq ifr;
  int fd, err;

  if ((fd = open("/dev/net/tun", O_RDWR)) < 0) {
    LOG_E(UTIL, "failed to open /dev/net/tun\n");
    return -1;
  }

  memset(&ifr, 0, sizeof(ifr));
  /* Flags: IFF_TUN   - TUN device (no Ethernet headers)
   *        IFF_TAP   - TAP device
   *
   *        IFF_NO_PI - Do not provide packet information
   */
  DevAssert(flag == IFF_TUN || flag == IFF_TAP);
  ifr.ifr_flags = flag | IFF_NO_PI;
#ifdef ENABLE_TUN_BACKPRESSURE
  ifr.ifr_flags |= IFF_BACKPRESSURE;
#endif
  strncpy(ifr.ifr_name, dev, sizeof(ifr.ifr_name) - 1);
  if ((err = ioctl(fd, TUNSETIFF, (void *)&ifr)) < 0) {
    close(fd);
    return err;
  }
  // According to https://www.kernel.org/doc/Documentation/networking/tuntap.txt, TUNSETIFF performs string
  // formatting on ifr_name. To ensure that the generated name is what we expect, check it here.
  AssertFatal(strcmp(ifr.ifr_name, dev) == 0, "Failed to create tun interface, expected ifname %s, got %s\n", dev, ifr.ifr_name);

  err = fcntl(fd, F_SETFL, O_NONBLOCK);
  if (err == -1) {
    close(fd);
    LOG_E(UTIL, "Error fcntl (%d:%s)\n", errno, strerror(errno));
    return err;
  }

  return fd;
}

void tuntap_reblock(int fd)
{
  int f = fcntl(fd, F_GETFL, 0);
  if (f == -1) {
    LOG_E(UTIL, "fcntl(F_GETFL) failed on fd %d: errno %d, %s\n", fd, errno, strerror(errno));
    return;
  }
  f &= ~O_NONBLOCK;
  if (fcntl(fd, F_SETFL, f) == -1)
    LOG_E(UTIL, "fcntl(F_SETFL) failed on fd %d: errno %d, %s\n", fd, errno, strerror(errno));
}

int tun_init_mbms(char *ifname)
{
  nas_sock_mbms_fd = tuntap_alloc(IFF_TUN, ifname);

  if (nas_sock_mbms_fd == -1) {
    LOG_E(UTIL, "Error opening mbms socket %s (%d:%s)\n", ifname, errno, strerror(errno));
    exit(1);
  }

  LOG_D(UTIL, "Opened socket %s with fd %d\n", ifname, nas_sock_mbms_fd);

  struct sockaddr_nl nas_src_addr = {0};
  nas_src_addr.nl_family = AF_NETLINK;
  nas_src_addr.nl_pid = 1;
  nas_src_addr.nl_groups = 0; /* not in mcast groups */
  bind(nas_sock_mbms_fd, (struct sockaddr *)&nas_src_addr, sizeof(nas_src_addr));

  return 1;
}

int tun_init(const char *ifname, int instance_id)
{
  nas_sock_fd[instance_id] = tuntap_alloc(IFF_TUN, ifname);

  if (nas_sock_fd[instance_id] == -1) {
    LOG_E(UTIL, "Error opening socket %s (%d:%s)\n", ifname, errno, strerror(errno));
    return 0;
  }

  LOG_I(UTIL, "Opened socket %s with fd nas_sock_fd[%d]=%d\n", ifname, instance_id, nas_sock_fd[instance_id]);
  return 1;
}

/*
 * \brief Do not generate IPv6 addresses (incl. link-local) on an interface.
 * Without a link-local address, the kernel sends no IPv6 Router Solicitation,
 * which would wake up an idle UE (MO Service Request) on an IPv4-only PDU
 * session. Uses netlink, as /proc/sys is read-only in containers.
 * Must be called before the interface is set up.
 * \param ifn the name of the interface to modify
 * \return true on success, false otherwise
 */
static bool disable_ipv6_addr_gen(const char *ifn)
{
  const size_t ifn_len = strlen(ifn) + 1;
  if (ifn_len > IFNAMSIZ) {
    LOG_W(OIP, "interface name %s too long\n", ifn);
    return false;
  }

  struct {
    struct nlmsghdr nh;
    struct ifinfomsg ifi;
    char attrs[64];
  } req = {0};
  req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifi));
  req.nh.nlmsg_type = RTM_SETLINK;
  req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
  req.ifi.ifi_family = AF_UNSPEC;
  // ifi_index 0: the kernel looks up the interface by IFLA_IFNAME
  req.ifi.ifi_index = 0;

  struct rtattr *name = (struct rtattr *)((char *)&req + NLMSG_ALIGN(req.nh.nlmsg_len));
  name->rta_type = IFLA_IFNAME;
  name->rta_len = RTA_LENGTH(ifn_len);
  memcpy(RTA_DATA(name), ifn, ifn_len);
  req.nh.nlmsg_len = NLMSG_ALIGN(req.nh.nlmsg_len) + RTA_ALIGN(name->rta_len);

  // IFLA_AF_SPEC { AF_INET6 { IFLA_INET6_ADDR_GEN_MODE = IN6_ADDR_GEN_MODE_NONE } }
  struct rtattr *af_spec = (struct rtattr *)((char *)&req + NLMSG_ALIGN(req.nh.nlmsg_len));
  af_spec->rta_type = IFLA_AF_SPEC;
  struct rtattr *inet6 = RTA_DATA(af_spec);
  inet6->rta_type = AF_INET6;
  struct rtattr *mode = RTA_DATA(inet6);
  mode->rta_type = IFLA_INET6_ADDR_GEN_MODE;
  mode->rta_len = RTA_LENGTH(sizeof(uint8_t));
  *(uint8_t *)RTA_DATA(mode) = IN6_ADDR_GEN_MODE_NONE;
  inet6->rta_len = RTA_LENGTH(RTA_ALIGN(mode->rta_len));
  af_spec->rta_len = RTA_LENGTH(inet6->rta_len);
  req.nh.nlmsg_len = NLMSG_ALIGN(req.nh.nlmsg_len) + RTA_ALIGN(af_spec->rta_len);

  int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
  if (fd < 0) {
    LOG_W(OIP, "netlink socket() failed: %d, %s\n", errno, strerror(errno));
    return false;
  }
  bool success = send(fd, &req, req.nh.nlmsg_len, 0) == req.nh.nlmsg_len;
  struct {
    struct nlmsghdr nh;
    struct nlmsgerr err;
  } ack = {0};
  success = success && recv(fd, &ack, sizeof(ack), 0) >= (ssize_t)sizeof(ack) && ack.nh.nlmsg_type == NLMSG_ERROR;
  if (success && ack.err.error != 0) {
    LOG_W(OIP, "disabling IPv6 address generation on %s failed: %s\n", ifn, strerror(-ack.err.error));
    success = false;
  }
  close(fd);
  return success;
}

/*
 * \brief set a genneric interface parameter
 * \param ifn the name of the interface to modify
 * \param if_addr the address that needs to be modified
 * \param operation one of SIOCSIFADDR (set interface address), SIOCSIFNETMASK
 *   (set network mask), SIOCSIFBRDADDR (set broadcast address), SIOCSIFFLAGS
 *   (set flags)
 * \return true on success, false otherwise
 */
static bool setInterfaceParameter(int sock_fd, const char *ifn, int af, const char *if_addr, int operation)
{
  DevAssert(af == AF_INET || af == AF_INET6);
  struct ifreq ifr = {0};
  strncpy(ifr.ifr_name, ifn, sizeof(ifr.ifr_name) - 1);
  struct in6_ifreq ifr6 = {0};

  void *ioctl_opt = NULL;
  if (af == AF_INET) {
    struct sockaddr_in addr = {.sin_family = AF_INET};
    int ret = inet_pton(af, if_addr, &addr.sin_addr);
    if (ret != 1) {
      LOG_E(OIP, "inet_pton(): cannot convert %s to IPv4 network address\n", if_addr);
      return false;
    }
    memcpy(&ifr.ifr_ifru.ifru_addr,&addr,sizeof(struct sockaddr_in));
    ioctl_opt = &ifr;
  } else {
    struct sockaddr_in6 addr6 = {.sin6_family = AF_INET6};
    int ret = inet_pton(af, if_addr, &addr6.sin6_addr);
    if (ret != 1) {
      LOG_E(OIP, "inet_pton(): cannot convert %s to IPv6 network address\n", if_addr);
      return false;
    }
    memcpy(&ifr6.ifr6_addr, &addr6.sin6_addr, sizeof(struct in6_addr));
    // we need to get the if index to put it into ifr6
    if (ioctl(sock_fd, SIOGIFINDEX, &ifr) < 0) {
      LOG_E(OIP, "ioctl() failed: errno %d, %s\n", errno, strerror(errno));
      return false;
    }
    ifr6.ifr6_ifindex = ifr.ifr_ifindex;
    ifr6.ifr6_prefixlen = 64;
    ioctl_opt = &ifr6;
  }

  bool success = ioctl(sock_fd, operation, ioctl_opt) == 0;
  if (!success)
    LOG_E(OIP, "Setting operation %d for %s: ioctl call failed: %d, %s\n", operation, ifn, errno, strerror(errno));
  return success;
}


/*
* \brief Get an interface's flags.
* \param[in]  sock_fd socket to use for getting the flags
* \param[in]  ifn the interface name for which to get flags
* \param[out] flags the flags of the interface
* \return true on success, false otherwise
*/
static bool get_if_flags(int sock_fd, const char *ifn, short *flags)
{
  struct ifreq ifr = {0};
  strncpy(ifr.ifr_name, ifn, sizeof(ifr.ifr_name) - 1);

  /* get flags of this interface: see netdevice(7) */
  int success = ioctl(sock_fd, SIOCGIFFLAGS, (caddr_t)&ifr) == 0;
  if (!success) {
    LOG_W(OIP, "On interface %s: ioctl() failed: %d, %s\n", ifn, errno, strerror(errno));
    return false;
  }
  *flags = ifr.ifr_flags;
  return true;
}

/*
 * \brief Set an interface's flags.
* \param[in]  sock_fd socket to use for setting the flags
* \param[in]  ifn the interface name for which to set flags
* \param[in]  flags the flags to set for the interface
* \return true on success, false otherwise
 */
static bool set_if_flags(int sock_fd, const char *ifn, short flags)
{
  struct ifreq ifr = {0};
  strncpy(ifr.ifr_name, ifn, sizeof(ifr.ifr_name) - 1);
  ifr.ifr_flags = flags;

  int success = ioctl(sock_fd, SIOCSIFFLAGS, (caddr_t)&ifr) == 0;
  if (!success) {
    LOG_W(OIP, "On interface %s: ioctl() failed: %d, %s\n", ifn, errno, strerror(errno));
    return false;
  }
  return true;
}

short tuntap_set_up(const char *ifname, int sock_fd)
{
  short flags = 0;
  if (!get_if_flags(sock_fd, ifname, &flags))
    return -1;

  flags |= IFF_UP;
  if (!set_if_flags(sock_fd, ifname, flags))
    return -1;

  return flags;
}

bool tun_config(const char *ifname, const char *ipv4, const char *ipv6)
{
  return tun_config_netmask(ifname, ipv4, "255.255.255.0", ipv6);
}

bool tun_config_netmask(const char *ifname, const char *ipv4, const char *ipv4_netmask, const char *ipv6)
{
  AssertFatal(ipv4 != NULL || ipv6 != NULL, "need to have IP address, but none given\n");

  int sock_fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (sock_fd < 0) {
    LOG_E(UTIL, "Failed creating socket for interface management: %d, %s\n", errno, strerror(errno));
    return false;
  }

  bool success = true;
  if (ipv4 != NULL)
    success = setInterfaceParameter(sock_fd, ifname, AF_INET, ipv4, SIOCSIFADDR);
  // set the machine network mask for IPv4
  if (success && ipv4 != NULL)
    success = setInterfaceParameter(sock_fd, ifname, AF_INET, ipv4_netmask, SIOCSIFNETMASK);

  if (ipv6 != NULL) {
    // for setting the IPv6 address, we need an IPv6 socket. For setting IPv4,
    // we need an IPv4 socket. So do all operations using IPv4 socket, except
    // for setting the IPv6
    int sock_fd = socket(AF_INET6, SOCK_DGRAM, 0);
    if (sock_fd < 0) {
      LOG_E(UTIL, "Failed creating socket for interface management: %d, %s\n", errno, strerror(errno));
      success = false;
    }
    success = success && setInterfaceParameter(sock_fd, ifname, AF_INET6, ipv6, SIOCSIFADDR);
    close(sock_fd);
  } else {
    // no IPv6 address: no IPv6 traffic (e.g., Router Solicitation) from the
    // kernel. Best effort: the interface works without it (e.g., IPv6 disabled)
    if (!disable_ipv6_addr_gen(ifname))
      LOG_W(OIP, "%s: IPv6 address generation not disabled, continuing\n", ifname);
  }

  if (success) {
    const short flags = tuntap_set_up(ifname, sock_fd);
    success = flags >= 0 && set_if_flags(sock_fd, ifname, (flags | IFF_NOARP | IFF_POINTOPOINT) & ~IFF_MULTICAST);
  }

  // Note: only the link-local IPv6 address is available at this point.
  // The global IPv6 address is assigned after receiving a Router Advertisement, which triggers SLAAC
  // (3GPP TS 23.501, Section 5.8.2.2.3; IETF RFC 4862).
  if (success)
    LOG_A(OIP, "TUN Interface %s successfully configured, IPv4 %s, IPv6 %s\n", ifname, ipv4, ipv6);
  else
    LOG_E(OIP, "Interface %s couldn't be configured (IPv4 %s, IPv6 %s)\n", ifname, ipv4, ipv6);

  close(sock_fd);
  return success;
}

bool tap_config(const char* ifname)
{
  int sock_fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (sock_fd < 0) {
    LOG_E(UTIL, "tap_config: failed creating socket %d, %s\n", errno, strerror(errno));
    return false;
  }

  const bool success = tuntap_set_up(ifname, sock_fd) >= 0;

  if (success)
    LOG_A(OIP, "TAP interface %s successfully configured\n", ifname);
  else
    LOG_E(OIP, "Tap interface %s couldn't be configured\n", ifname);

  close(sock_fd);
  return success;
}

void setup_ue_ipv4_route(const char *ifname, const char *ipv4)
{
  /* One table per interface, numbered from its index: the index is unique on the host, while the UE instance and the
     PDU session ID are unique in one UE process only, and several UE processes can run on one host */
  const unsigned int ifindex = if_nametoindex(ifname);
  if (ifindex == 0) {
    LOG_E(UTIL, "No interface %s for the IPv4 policy routing of %s\n", ifname, ipv4);
    return;
  }
  const int table_id = 100000 + ifindex;

  /* the rules of a previous UE with this address or this table (a process killed, a new PDU session) are removed
     first: they are never deleted otherwise, and every packet of the host walks the rule list */
  char command_line[1000];
  int res = snprintf(command_line,
                     sizeof(command_line),
                     "while ip rule del from %s/32 2>/dev/null; do :; done; "
                     "while ip rule del to %s/32 2>/dev/null; do :; done; "
                     "while ip rule del table %d 2>/dev/null; do :; done; "
                     "ip rule add from %s/32 table %d && "
                     "ip rule add to %s/32 table %d && "
                     "ip route replace default dev %s table %d",
                     ipv4,
                     ipv4,
                     table_id,
                     ipv4,
                     table_id,
                     ipv4,
                     table_id,
                     ifname,
                     table_id);

  if (res < 0 || res >= sizeof(command_line)) {
    LOG_E(UTIL, "Could not create ip rule/route commands string\n");
    return;
  }
  background_system(command_line);
}

int tun_generate_ifname(char *ifname, const char *ifprefix, int instance_id)
{
  return snprintf(ifname, IFNAMSIZ, "%s%d", ifprefix, instance_id + 1);
}

int tuntap_generate_ue_ifname(char *ifname, int flag, int instance_id, int pdu_session_id)
{
  DevAssert(flag == IFF_TUN || flag == IFF_TAP);
  char pdu_session_string[10];
  snprintf(pdu_session_string, sizeof(pdu_session_string), "p%d", pdu_session_id);
  const char *basename = flag == IFF_TUN ? "oaitun_ue" : "oaitap_ue";
  // ifname: oaitun_ue<ue_id+1>[p<pdu_session_id>] when not default
  return snprintf(ifname, IFNAMSIZ, "%s%d%s", basename, instance_id + 1, pdu_session_id == -1 ? "" : pdu_session_string);
}

void tuntap_destroy(const char *dev)
{
  // Use a new socket for ioctl operations
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    LOG_E(UTIL, "Failed to create socket for interface teardown: %d, %s\n", errno, strerror(errno));
    return;
  }

  // interface not up => down
  short flags = 0;
  bool success = get_if_flags(fd, dev, &flags);
  success = success && set_if_flags(fd, dev, flags & ~IFF_UP);
  if (success) {
    LOG_I(UTIL, "Interface %s is now down.\n", dev);
  } // no else: get_if_flags()/set_if_flags() should have printed error
  close(fd);
}
