#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "net.h"

// xv6's ethernet and IP addresses
static uint8 local_mac[ETHADDR_LEN] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
static uint32 local_ip = MAKE_IP_ADDR(10, 0, 2, 15);

// qemu host's ethernet address.
static uint8 host_mac[ETHADDR_LEN] = { 0x52, 0x55, 0x0a, 0x00, 0x02, 0x02 };

static struct spinlock netlock; // 保护全局 sockets 链表的锁

// Socket 结构：代表一个绑定的端口
struct sock
{
  struct sock *next;        // 全局链表
  int rport;                // 绑定的本地端口
  struct rx_node *rxq;      // 接收队列头
  struct rx_node *rxq_tail; // 接收队列尾
  int len;                  // 队列中包的数量
  struct spinlock lock;     // 保护该 socket 的锁
};

struct sock *sockets; // 全局链表头，保存所有已绑定的 socket

// 链表节点：用来在队列中保存一个数据包
struct rx_node
{
  struct rx_node *next;
  char *buf; // 指向实际存放数据的物理页 (Raw Packet Buffer)
  int len;   // 数据包总长度
};

void
netinit(void)
{
  initlock(&netlock, "netlock");
}


//
// bind(int port)
// prepare to receive UDP packets address to the port,
// i.e. allocate any queues &c needed.
//
uint64
sys_bind(void)
{
  //
  // Your code here.
  //

  int port;
  struct sock *s;

  // 1. 获取用户端口
  argint(0, &port);

  // 保护全局 sockets 链表
  acquire(&netlock);

  // 2. 检查端口是否已经被占用
  for (s = sockets; s; s = s->next)
  {
    if (s->rport == port)
    {
      release(&netlock);
      return -1; // 端口已被绑定
    }
  }

  // 3. 创建新 Socket
  s = (struct sock *)kalloc();
  if (s == 0)
  {
    release(&netlock);
    return -1;
  }

  // 初始化 Socket 字段
  memset(s, 0, sizeof(*s));
  s->rport = port;
  initlock(&s->lock, "sock");

  // 4. 插入全局链表 (头插法)
  s->next = sockets;
  sockets = s;

  release(&netlock);
  return 0;
}

//
// unbind(int port)
// release any resources previously created by bind(port);
// from now on UDP packets addressed to port should be dropped.
//
uint64
sys_unbind(void)
{
  //
  // Optional: Your code here.
  //

  return 0;
}

//
// recv(int dport, int *src, short *sport, char *buf, int maxlen)
// if there's a received UDP packet already queued that was
// addressed to dport, then return it.
// otherwise wait for such a packet.
//
// sets *src to the IP source address.
// sets *sport to the UDP source port.
// copies up to maxlen bytes of UDP payload to buf.
// returns the number of bytes copied,
// and -1 if there was an error.
//
// dport, *src, and *sport are host byte order.
// bind(dport) must previously have been called.
//
uint64
sys_recv(void)
{
  //
  // Your code here.
  //
  int dport;
  uint64 src_addr;   // 用户空间指针
  uint64 sport_addr; // 用户空间指针
  uint64 buf_addr;   // 用户空间指针
  int maxlen;

  struct sock *s;
  struct rx_node *node;
  int ret_len;

  // 获取参数
  argint(0, &dport);
  argaddr(1, &src_addr);
  argaddr(2, &sport_addr);
  argaddr(3, &buf_addr);
  argint(4, &maxlen);

  // 1. 查找 Socket
  acquire(&netlock);
  for (s = sockets; s; s = s->next)
  {
    if (s->rport == dport)
      break;
  }
  release(&netlock);
  if (s == 0)
    return -1;

  // 2. 等待数据
  acquire(&s->lock);
  while (s->rxq == 0)
  {
    sleep(s, &s->lock);
  }

  // 3. 取出节点 (Dequeue)
  node = s->rxq;
  s->rxq = node->next;
  if (s->rxq == 0)
    s->rxq_tail = 0;
  s->len--;
  release(&s->lock);

  // 4. 解析头部以提取信息
  // 依然需要重新定位头部
  struct ip *iphdr = (struct ip *)(node->buf + sizeof(struct eth));
  struct udp *udphdr = (struct udp *)((char *)iphdr + sizeof(struct ip));

  // 计算 Payload 长度
  uint16 ulen = ntohs(udphdr->ulen);
  ret_len = ulen - 8; // 减去 UDP 头部长度
  if (ret_len > maxlen)
    ret_len = maxlen;

  // 5. 拷贝数据到用户空间

  // A. 源 IP
  uint32 src_ip = ntohl(iphdr->ip_src);
  if (copyout(myproc()->pagetable, src_addr, (char *)&src_ip, sizeof(src_ip)) < 0)
    goto bad;

  // B. 源 Port
  uint16 src_port = ntohs(udphdr->sport);
  if (copyout(myproc()->pagetable, sport_addr, (char *)&src_port, sizeof(src_port)) < 0)
    goto bad;

  // C. Payload
  char *payload = (char *)udphdr + sizeof(struct udp);
  if (copyout(myproc()->pagetable, buf_addr, payload, ret_len) < 0)
    goto bad;

  // 6. 释放资源
  kfree(node->buf); // 释放数据包内存 (4KB)
  kfree(node);      // 释放链表节点内存 (4KB)
  return ret_len;

bad:
  kfree(node->buf);
  kfree(node);
  return -1;
}

// This code is lifted from FreeBSD's ping.c, and is copyright by the Regents
// of the University of California.
static unsigned short
in_cksum(const unsigned char *addr, int len)
{
  int nleft = len;
  const unsigned short *w = (const unsigned short *)addr;
  unsigned int sum = 0;
  unsigned short answer = 0;

  /*
   * Our algorithm is simple, using a 32 bit accumulator (sum), we add
   * sequential 16 bit words to it, and at the end, fold back all the
   * carry bits from the top 16 bits into the lower 16 bits.
   */
  while (nleft > 1)  {
    sum += *w++;
    nleft -= 2;
  }

  /* mop up an odd byte, if necessary */
  if (nleft == 1) {
    *(unsigned char *)(&answer) = *(const unsigned char *)w;
    sum += answer;
  }

  /* add back carry outs from top 16 bits to low 16 bits */
  sum = (sum & 0xffff) + (sum >> 16);
  sum += (sum >> 16);
  /* guaranteed now that the lower 16 bits of sum are correct */

  answer = ~sum; /* truncate to 16 bits */
  return answer;
}

//
// send(int sport, int dst, int dport, char *buf, int len)
//
uint64
sys_send(void)
{
  struct proc *p = myproc();
  int sport;
  int dst;
  int dport;
  uint64 bufaddr;
  int len;

  argint(0, &sport);
  argint(1, &dst);
  argint(2, &dport);
  argaddr(3, &bufaddr);
  argint(4, &len);

  int total = len + sizeof(struct eth) + sizeof(struct ip) + sizeof(struct udp);
  if(total > PGSIZE)
    return -1;

  char *buf = kalloc();
  if(buf == 0){
    printf("sys_send: kalloc failed\n");
    return -1;
  }
  memset(buf, 0, PGSIZE);

  struct eth *eth = (struct eth *) buf;
  memmove(eth->dhost, host_mac, ETHADDR_LEN);
  memmove(eth->shost, local_mac, ETHADDR_LEN);
  eth->type = htons(ETHTYPE_IP);

  struct ip *ip = (struct ip *)(eth + 1);
  ip->ip_vhl = 0x45; // version 4, header length 4*5
  ip->ip_tos = 0;
  ip->ip_len = htons(sizeof(struct ip) + sizeof(struct udp) + len);
  ip->ip_id = 0;
  ip->ip_off = 0;
  ip->ip_ttl = 100;
  ip->ip_p = IPPROTO_UDP;
  ip->ip_src = htonl(local_ip);
  ip->ip_dst = htonl(dst);
  ip->ip_sum = in_cksum((unsigned char *)ip, sizeof(*ip));

  struct udp *udp = (struct udp *)(ip + 1);
  udp->sport = htons(sport);
  udp->dport = htons(dport);
  udp->ulen = htons(len + sizeof(struct udp));

  char *payload = (char *)(udp + 1);
  if(copyin(p->pagetable, payload, bufaddr, len) < 0){
    kfree(buf);
    printf("send: copyin failed\n");
    return -1;
  }

  e1000_transmit(buf, total);

  return 0;
}

void
ip_rx(char *buf, int len)
{
  // don't delete this printf; make grade depends on it.
  static int seen_ip = 0;
  if(seen_ip == 0)
    printf("ip_rx: received an IP packet\n");
  seen_ip = 1;

  //
  // Your code here.
  //
  struct ip *iphdr;
  struct udp *udphdr;
  struct sock *s;
  uint16 dport;

  // 1. 解析协议头
  // buf 指向 Ethernet Header。
  // IP Header 在 Ethernet Header (14 bytes) 之后
  iphdr = (struct ip *)(buf + sizeof(struct eth));

  // 检查是否为 UDP 协议
  if (iphdr->ip_p != IPPROTO_UDP)
  {
    kfree(buf); // 不是 UDP，丢弃并释放内存
    return;
  }

  // UDP Header 在 IP Header (20 bytes) 之后
  udphdr = (struct udp *)((char *)iphdr + sizeof(struct ip));

  // 获取目标端口 (注意字节序转换)
  dport = ntohs(udphdr->dport);

  // 2. 查找 Socket
  acquire(&netlock);
  for (s = sockets; s; s = s->next)
  {
    if (s->rport == dport)
      break;
  }
  release(&netlock);

  // 3. 如果没人绑定这个端口，或者队列满了 -> 丢弃
  if (s == 0)
  {
    kfree(buf);
    return;
  }

  acquire(&s->lock);
  if (s->len >= 16)
  {
    release(&s->lock);
    kfree(buf); // 队列满，丢包并释放内存
    return;
  }

  // 4. 入队
  // 需要分配一个新的节点来存这个 buf 指针
  struct rx_node *node = (struct rx_node *)kalloc();
  if (node == 0)
  {
    release(&s->lock);
    kfree(buf); // 节点分配失败，丢包
    return;
  }

  node->buf = buf; // 保存数据包的指针
  node->len = len; // 保存长度
  node->next = 0;

  // 尾插法加入 Socket 队列
  if (s->rxq)
  {
    s->rxq_tail->next = node;
    s->rxq_tail = node;
  }
  else
  {
    s->rxq = node;
    s->rxq_tail = node;
  }
  s->len++;

  // 唤醒等待者
  wakeup(s);
  release(&s->lock);
}

//
// send an ARP reply packet to tell qemu to map
// xv6's ip address to its ethernet address.
// this is the bare minimum needed to persuade
// qemu to send IP packets to xv6; the real ARP
// protocol is more complex.
//
void
arp_rx(char *inbuf)
{
  static int seen_arp = 0;

  if(seen_arp){
    kfree(inbuf);
    return;
  }
  printf("arp_rx: received an ARP packet\n");
  seen_arp = 1;

  struct eth *ineth = (struct eth *) inbuf;
  struct arp *inarp = (struct arp *) (ineth + 1);

  char *buf = kalloc();
  if(buf == 0)
    panic("send_arp_reply");
  
  struct eth *eth = (struct eth *) buf;
  memmove(eth->dhost, ineth->shost, ETHADDR_LEN); // ethernet destination = query source
  memmove(eth->shost, local_mac, ETHADDR_LEN); // ethernet source = xv6's ethernet address
  eth->type = htons(ETHTYPE_ARP);

  struct arp *arp = (struct arp *)(eth + 1);
  arp->hrd = htons(ARP_HRD_ETHER);
  arp->pro = htons(ETHTYPE_IP);
  arp->hln = ETHADDR_LEN;
  arp->pln = sizeof(uint32);
  arp->op = htons(ARP_OP_REPLY);

  memmove(arp->sha, local_mac, ETHADDR_LEN);
  arp->sip = htonl(local_ip);
  memmove(arp->tha, ineth->shost, ETHADDR_LEN);
  arp->tip = inarp->sip;

  e1000_transmit(buf, sizeof(*eth) + sizeof(*arp));

  kfree(inbuf);
}

void
net_rx(char *buf, int len)
{
  struct eth *eth = (struct eth *) buf;

  if(len >= sizeof(struct eth) + sizeof(struct arp) &&
     ntohs(eth->type) == ETHTYPE_ARP){
    arp_rx(buf);
  } else if(len >= sizeof(struct eth) + sizeof(struct ip) &&
     ntohs(eth->type) == ETHTYPE_IP){
    ip_rx(buf, len);
  } else {
    kfree(buf);
  }
}
