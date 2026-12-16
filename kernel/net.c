/* Nex network stack: NIC glue (drivers in nic.c), DHCP, ARP, IPv4, ICMP, UDP, TCP, loopback, BSD-style sockets */
#include "kernel.h"

void sleep_ticks(uint32_t n);
#define ETH_ARP 0x0806
#define ETH_IP  0x0800
#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_RAW 3

static uint8_t my_mac[6]; static uint32_t my_ip=0x0A00020F, my_mask=0xFFFFFF00, my_gw=0x0A000202, my_dns=0x0A000203; /* host order */
extern int sys_trace; int net_trace;   /* set to 1 for per-datagram UDP logging */
static int nic_ok;
static int nic_irq, nic_chan;
static uint32_t rx_packets, tx_packets, rx_bytes, tx_bytes;

static inline uint16_t bswap16(uint16_t v){ return (v>>8)|(v<<8); }
static inline uint32_t bswap32(uint32_t v){ return (v>>24)|((v>>8)&0xFF00)|((v<<8)&0xFF0000)|(v<<24); }
#define htons bswap16
#define ntohs bswap16
#define htonl bswap32
#define ntohl bswap32

/* ------------------------------- NIC glue + DHCP ------------------------------- */
#define TP_MAC 64
#ifndef ENOPROTOOPT
#define ENOPROTOOPT 92
#endif
static void packet_tap(const uint8_t *f, int len, int pkttype, int ifindex);
static void nic_irq_handler(struct regs *r){ (void)r; nic_irq_ack(); wakeup(&nic_chan); }
static void nic_send(const uint8_t *frame, int len){
    if (!nic_ok) return;
    nic_tx(frame,len); tx_packets++; tx_bytes+=len;
    packet_tap(frame,len,4,2);                         /* packet sockets also see what we send (PACKET_OUTGOING) */
}
static const char *nic_name;
static uint16_t csum16(const void *p, int n){
    uint32_t s=0; const uint8_t *b=p; for (;n>1;n-=2,b+=2) s+=(b[0]<<8)|b[1]; if (n) s+=b[0]<<8;
    while (s>>16) s=(s&0xFFFF)+(s>>16); return (uint16_t)~s;
}
#if CONFIG_NET_DHCP
static uint32_t dhcp_xid, dhcp_offer_ip, dhcp_server; static int dhcp_state, dhcp_tries; static uint32_t dhcp_next;   /* 0 idle 1 discover 2 request 3 bound 4 gave up */
static void dhcp_send(int type){
    uint8_t f[400]; memset(f,0,sizeof f);
    memset(f,0xFF,6); memcpy(f+6,my_mac,6); f[12]=0x08; f[13]=0x00;
    uint8_t *ip=f+14, *u=f+34, *bp=f+42;
    bp[0]=1; bp[1]=1; bp[2]=6; bp[4]=dhcp_xid>>24; bp[5]=dhcp_xid>>16; bp[6]=dhcp_xid>>8; bp[7]=dhcp_xid; bp[10]=0x80;    /* broadcast flag */
    memcpy(bp+28,my_mac,6); bp[236]=99; bp[237]=130; bp[238]=83; bp[239]=99;
    uint8_t *o=bp+240; *o++=53; *o++=1; *o++=type;
    *o++=61; *o++=7; *o++=1; memcpy(o,my_mac,6); o+=6;
    if (type==3){ *o++=50; *o++=4; uint32_t v=htonl(dhcp_offer_ip); memcpy(o,&v,4); o+=4; *o++=54; *o++=4; v=htonl(dhcp_server); memcpy(o,&v,4); o+=4; }
    *o++=12; *o++=3; *o++='n'; *o++='e'; *o++='x';
    *o++=55; *o++=3; *o++=1; *o++=3; *o++=6; *o++=255;
    int ulen=(int)(o-bp)+8; if (ulen<308) ulen=308; int iplen=ulen+20;
    ip[0]=0x45; ip[2]=iplen>>8; ip[3]=iplen; ip[6]=0x40; ip[8]=64; ip[9]=17; memset(ip+16,0xFF,4);
    uint16_t c=csum16(ip,20); ip[10]=c>>8; ip[11]=c;
    u[1]=68; u[3]=67; u[4]=ulen>>8; u[5]=ulen;
    nic_send(f,14+iplen);
}
static void dhcp_input(const uint8_t *bp, int len){
    if (len<244 || bp[0]!=2 || memcmp(bp+28,my_mac,6)) return;
    uint32_t xid=((uint32_t)bp[4]<<24)|(bp[5]<<16)|(bp[6]<<8)|bp[7]; if (xid!=dhcp_xid) return;
    if (bp[236]!=99||bp[237]!=130||bp[238]!=83||bp[239]!=99) return;
    int type=0; uint32_t mask=0, gw=0, dns=0, srv=0, lease=0; const uint8_t *o=bp+240, *end=bp+len;
    while (o<end && *o!=255){
        if (*o==0){ o++; continue; } if (o+1>=end) break; int t=o[0], l=o[1]; if (o+2+l>end) break; const uint8_t *v=o+2;
        if (t==53) type=v[0]; else if (t==1&&l>=4) mask=ntohl(*(uint32_t*)v); else if (t==3&&l>=4) gw=ntohl(*(uint32_t*)v);
        else if (t==6&&l>=4) dns=ntohl(*(uint32_t*)v); else if (t==54&&l>=4) srv=ntohl(*(uint32_t*)v); else if (t==51&&l>=4) lease=ntohl(*(uint32_t*)v);
        o+=2+l;
    }
    uint32_t yi=ntohl(*(uint32_t*)(bp+16));
    if (type==2 && dhcp_state==1){
        dhcp_offer_ip=yi; dhcp_server=srv; dhcp_state=2; dhcp_tries=0; dhcp_next=ticks;
        klogf("[dhcp] offer %u.%u.%u.%u from %u.%u.%u.%u\n",yi>>24,(yi>>16)&255,(yi>>8)&255,yi&255,srv>>24,(srv>>16)&255,(srv>>8)&255,srv&255);
    } else if (type==5 && dhcp_state==2){
        my_ip=yi; if (mask) my_mask=mask; if (gw) my_gw=gw; if (dns) my_dns=dns; dhcp_state=3;
        klogf("[dhcp] bound: ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u dns %u.%u.%u.%u lease %us\n",
              my_ip>>24,(my_ip>>16)&255,(my_ip>>8)&255,my_ip&255, my_mask>>24,(my_mask>>16)&255,(my_mask>>8)&255,my_mask&255,
              my_gw>>24,(my_gw>>16)&255,(my_gw>>8)&255,my_gw&255, my_dns>>24,(my_dns>>16)&255,(my_dns>>8)&255,my_dns&255, lease);
    } else if (type==6){ dhcp_state=1; dhcp_tries=0; dhcp_next=ticks; klogf("[dhcp] NAK, restarting\n"); }
}
static void dhcp_tick(void){
    if (!nic_ok || dhcp_state>=3 || (int32_t)(ticks-dhcp_next)<0) return;
    if (dhcp_state==0){ dhcp_state=1; dhcp_xid=0x4E455800u^ticks^(my_mac[4]<<8)^my_mac[5]; }
    if (dhcp_tries>=6){ dhcp_state=1; dhcp_tries=0; dhcp_next=ticks+1000;       /* keep the fallback address for now, ask again in 10 s (the link may have come up late) */
        klogf("[dhcp] no answer, using the static fallback ip %u.%u.%u.%u/24 gw %u.%u.%u.%u\n",my_ip>>24,(my_ip>>16)&255,(my_ip>>8)&255,my_ip&255,my_gw>>24,(my_gw>>16)&255,(my_gw>>8)&255,my_gw&255); return; }
    klogf("[dhcp] %s (try %d)\n",dhcp_state==1?"DISCOVER":"REQUEST",dhcp_tries+1);
    dhcp_send(dhcp_state==1?1:3); dhcp_tries++; dhcp_next=ticks+150;
}

#else
static void dhcp_input(const uint8_t *bp, int len){ (void)bp; (void)len; }
static void dhcp_tick(void){}
static int dhcp_state=4;
#endif

/* ------------------------------- ARP ------------------------------- */
struct arp_ent { uint32_t ip; uint8_t mac[6]; int valid; };
static struct arp_ent arp_tab[16]; static int arp_rr;
static const uint8_t bcast[6]={0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
static int arp_lookup(uint32_t ip, uint8_t *mac){
    for (int i=0;i<16;i++) if (arp_tab[i].valid && arp_tab[i].ip==ip){ memcpy(mac,arp_tab[i].mac,6); return 1; }
    return 0;
}
static void arp_learn(uint32_t ip, const uint8_t *mac){
    for (int i=0;i<16;i++) if (arp_tab[i].valid && arp_tab[i].ip==ip){ memcpy(arp_tab[i].mac,mac,6); return; }
    int i=arp_rr++&15; arp_tab[i].ip=ip; memcpy(arp_tab[i].mac,mac,6); arp_tab[i].valid=1;
}
static void eth_send(const uint8_t *dst, uint16_t type, const void *payload, int len){
    uint8_t f[1600]; if (len>1500) return;
    memcpy(f,dst,6); memcpy(f+6,my_mac,6); f[12]=type>>8; f[13]=type&0xFF; memcpy(f+14,payload,len);
    nic_send(f,14+len);
}
static void arp_send(uint16_t op, const uint8_t *dmac, uint32_t dip){
    uint8_t p[28]; p[0]=0; p[1]=1; p[2]=8; p[3]=0; p[4]=6; p[5]=4; p[6]=op>>8; p[7]=op&0xFF;
    memcpy(p+8,my_mac,6); uint32_t sip=htonl(my_ip); memcpy(p+14,&sip,4);
    if (op==1) memset(p+18,0,6); else memcpy(p+18,dmac,6);
    uint32_t d=htonl(dip); memcpy(p+24,&d,4);
    eth_send(op==1?bcast:dmac,ETH_ARP,p,28);
}
static void arp_input(const uint8_t *p, int len){
    if (len<28) return;
    uint16_t op=(p[6]<<8)|p[7]; uint32_t sip, tip; memcpy(&sip,p+14,4); memcpy(&tip,p+24,4);
    sip=ntohl(sip); tip=ntohl(tip);
    arp_learn(sip,p+8);
    if (op==1 && tip==my_ip) arp_send(2,p+8,sip);
}

/* ------------------------------- IP ------------------------------- */
static uint16_t csum(const void *data, int len, uint32_t init){
    const uint8_t *p=data; uint32_t s=init;
    while (len>1){ s+=(p[0]<<8)|p[1]; p+=2; len-=2; }
    if (len) s+=p[0]<<8;
    while (s>>16) s=(s&0xFFFF)+(s>>16);
    return (uint16_t)~s;
}
static uint32_t pseudo_sum(uint32_t src, uint32_t dst, int proto, int len){
    return (src>>16)+(src&0xFFFF)+(dst>>16)+(dst&0xFFFF)+proto+len;
}
struct pkt { struct pkt *next; uint32_t src; uint16_t sport; int len; uint8_t data[1]; };
static struct pkt *lo_head, *lo_tail;
static uint16_t ip_id;
static void ip_input(const uint8_t *p, int len, int from_lo);

static int is_local(uint32_t ip){ return (ip>>24)==127 || ip==my_ip; }
static void lo_inject(const uint8_t *ip, int tl){
    struct pkt *k=kmalloc(sizeof *k+tl); if(!k) return; k->next=NULL; k->len=tl; memcpy(k->data,ip,tl);
    if (lo_tail) lo_tail->next=k; else lo_head=k; lo_tail=k; wakeup(&nic_chan);
    uint8_t fr[14+1500]; if (tl<=1500){ memset(fr,0,12); fr[12]=0x08; fr[13]=0x00; memcpy(fr+14,ip,tl); packet_tap(fr,14+tl,4,1); }   /* "lo" capture */
}
/* route and transmit a complete IPv4 packet */
static int ip_send_packet(uint8_t *buf, int tl, uint32_t dst){
    if (is_local(dst)){ lo_inject(buf,tl); return 0; }
    uint32_t nh=((dst&my_mask)==(my_ip&my_mask))?dst:my_gw;
    uint8_t mac[6];
    if (dst==0xFFFFFFFF) memcpy(mac,bcast,6);
    else if (!arp_lookup(nh,mac)){
        for (int tries=0;tries<4;tries++){
            arp_send(1,NULL,nh);
            for (int w=0;w<30;w++){ if (arp_lookup(nh,mac)) goto have; sleep_ticks(1); if (sig_pending(current)) return -EINTR; }
        }
        return -113; /* EHOSTUNREACH */
    }
have:
    eth_send(mac,ETH_IP,buf,tl); return 0;
}
static int ip_output(uint32_t src, uint32_t dst, int proto, const void *payload, int len){
    uint8_t buf[1600]; if (len>1480) return -90;
    buf[0]=0x45; buf[1]=0; uint16_t tl=20+len; buf[2]=tl>>8; buf[3]=tl&0xFF;
    uint16_t id=++ip_id; buf[4]=id>>8; buf[5]=id&0xFF; buf[6]=0x40; buf[7]=0; buf[8]=64; buf[9]=proto; buf[10]=buf[11]=0;
    uint32_t s=htonl(src), d=htonl(dst); memcpy(buf+12,&s,4); memcpy(buf+16,&d,4);
    uint16_t c=csum(buf,20,0); buf[10]=c>>8; buf[11]=c&0xFF;
    memcpy(buf+20,payload,len);
    return ip_send_packet(buf,tl,dst);
}

/* ------------------------------- sockets ------------------------------- */
#define RXCAP 16384
#define TXCAP 16384
enum { TS_CLOSED, TS_LISTEN, TS_SYN_SENT, TS_SYN_RCVD, TS_ESTAB, TS_FIN1, TS_FIN2, TS_CLOSE_WAIT, TS_CLOSING, TS_LAST_ACK, TS_TIME_WAIT };
struct nsock {
    int type, proto, used, orphan; uint32_t lip, rip; uint16_t lport, rport; int bound, connected;
    int state; uint32_t iss, snd_una, snd_nxt, snd_wnd, rcv_nxt, tx_base, fin_seq; int fin_pending, fin_sent, fin_rcvd, err;
    uint8_t *rxb; uint32_t rxh, rxn; uint8_t *txb; uint32_t txh, txn;
    uint32_t rto_at; int retries; uint32_t tw_at;
    struct pkt *q, *qt; int qn;
    struct nsock *acc[8]; int nacc; struct nsock *parent;
    int refs; int nonblock;
    int fam;                 /* 0 = AF_INET, 17 = AF_PACKET, 16 = AF_NETLINK */
    int hdrincl, ifindex; uint16_t pproto; uint32_t nlpid;
    uint8_t *ring_raw, *ring; uint32_t ring_len, ring_frames, ring_fsize, ring_head, tp_drops, tp_packets;   /* TPACKET_V2 receive ring */
};
#define MAXS 64
static struct nsock socks[MAXS];
static uint16_t eph=49152;

static struct nsock *sock_new(void){ for (int i=0;i<MAXS;i++) if(!socks[i].used){ memset(&socks[i],0,sizeof socks[i]); socks[i].used=1; socks[i].refs=1; return &socks[i]; } return NULL; }
static void sock_free(struct nsock *s){
    if (s->rxb) kfree(s->rxb); if (s->txb) kfree(s->txb); if (s->ring_raw) kfree(s->ring_raw);
    while (s->q){ struct pkt *p=s->q; s->q=p->next; kfree(p); }
    for (int i=0;i<s->nacc;i++){ s->acc[i]->parent=NULL; s->acc[i]->orphan=1; if (s->acc[i]->state==TS_ESTAB){ } }
    memset(s,0,sizeof *s);
}
static uint16_t alloc_port(void){ for(;;){ if(++eph<49152) eph=49152; int used=0; for(int i=0;i<MAXS;i++) if(socks[i].used && socks[i].lport==eph) used=1; if(!used) return eph; } }
static uint32_t rnd32(void){ static uint32_t x=0x1234567; x^=x<<13; x^=x>>17; x^=x<<5; return x^(ticks*7919); }

/* ----- TCP ----- */
#define TH_FIN 1
#define TH_SYN 2
#define TH_RST 4
#define TH_PSH 8
#define TH_ACK 16
static void tcp_send_seg(struct nsock *s, uint32_t seq, uint32_t ack, int flags, const uint8_t *data, int len, int syn_mss){
    uint8_t seg[1500]; int hl=syn_mss?24:20;
    uint32_t src=s->lip?s->lip:my_ip;
    memset(seg,0,hl);
    seg[0]=s->lport>>8; seg[1]=s->lport&0xFF; seg[2]=s->rport>>8; seg[3]=s->rport&0xFF;
    seg[4]=seq>>24; seg[5]=seq>>16; seg[6]=seq>>8; seg[7]=seq;
    seg[8]=ack>>24; seg[9]=ack>>16; seg[10]=ack>>8; seg[11]=ack;
    seg[12]=(hl/4)<<4; seg[13]=flags;
    uint32_t wnd=RXCAP-s->rxn; if (wnd>65535) wnd=65535; seg[14]=wnd>>8; seg[15]=wnd&0xFF;
    if (syn_mss){ seg[20]=2; seg[21]=4; seg[22]=1460>>8; seg[23]=1460&0xFF; }
    if (len) memcpy(seg+hl,data,len);
    uint16_t c=csum(seg,hl+len,pseudo_sum(src,s->rip,6,hl+len)); seg[16]=c>>8; seg[17]=c&0xFF;
    ip_output(src,s->rip,6,seg,hl+len);
}
static void tcp_rst_reply(uint32_t src, uint32_t dst, uint16_t sp, uint16_t dp, uint32_t seq, uint32_t ack, int flags){
    struct nsock t; memset(&t,0,sizeof t); t.lip=dst; t.rip=src; t.lport=dp; t.rport=sp;
    tcp_send_seg(&t,seq,ack,flags,NULL,0,0);
}
static void tcp_output(struct nsock *s){
    if (s->state!=TS_ESTAB && s->state!=TS_CLOSE_WAIT && s->state!=TS_FIN1 && s->state!=TS_LAST_ACK && s->state!=TS_CLOSING) return;
    for (;;){
        uint32_t data_end=s->tx_base+s->txn;
        int32_t avail=(int32_t)(data_end-s->snd_nxt);
        uint32_t inflight=s->snd_nxt-s->snd_una;
        uint32_t wnd=s->snd_wnd?s->snd_wnd:1; if (wnd>8192) wnd=8192;
        if (avail>0 && inflight<wnd){
            int n=avail; if(n>1460) n=1460; if((uint32_t)n>wnd-inflight) n=wnd-inflight;
            uint8_t tmp[1460]; uint32_t off=s->snd_nxt-s->tx_base;
            for (int i=0;i<n;i++) tmp[i]=s->txb[(s->txh+off+i)%TXCAP];
            tcp_send_seg(s,s->snd_nxt,s->rcv_nxt,TH_ACK|TH_PSH,tmp,n,0);
            if (s->snd_nxt==s->snd_una) s->rto_at=ticks+100;
            s->snd_nxt+=n; continue;
        }
        if (s->fin_pending && !s->fin_sent && avail<=0){
            tcp_send_seg(s,s->snd_nxt,s->rcv_nxt,TH_ACK|TH_FIN,NULL,0,0);
            s->fin_seq=s->snd_nxt; s->snd_nxt++; s->fin_sent=1; s->rto_at=ticks+100; continue;
        }
        break;
    }
}
static void tcp_ack_now(struct nsock *s){ tcp_send_seg(s,s->snd_nxt,s->rcv_nxt,TH_ACK,NULL,0,0); }

static struct nsock *tcp_find(uint32_t lip, uint16_t lport, uint32_t rip, uint16_t rport){
    struct nsock *l=NULL;
    for (int i=0;i<MAXS;i++){
        struct nsock *s=&socks[i]; if(!s->used||s->type!=SOCK_STREAM||s->lport!=lport) continue;
        if (s->state==TS_LISTEN){ l=s; continue; }
        if (s->rip==rip && s->rport==rport && s->state!=TS_CLOSED) return s;
    }
    (void)lip; return l;
}
static void tcp_input(uint32_t src, uint32_t dst, const uint8_t *t, int len){
    if (len<20) return;
    if (csum(t,len,pseudo_sum(src,dst,6,len))!=0) return;
    uint16_t sp=(t[0]<<8)|t[1], dp=(t[2]<<8)|t[3];
    uint32_t seq=(t[4]<<24)|(t[5]<<16)|(t[6]<<8)|t[7], ack=(t[8]<<24)|(t[9]<<16)|(t[10]<<8)|t[11];
    int hl=(t[12]>>4)*4, fl=t[13]; uint32_t wnd=(t[14]<<8)|t[15];
    if (hl<20||hl>len) return;
    const uint8_t *pl=t+hl; int pn=len-hl;
    struct nsock *s=tcp_find(dst,dp,src,sp);
    if (!s){ if (!(fl&TH_RST)){ if (fl&TH_ACK) tcp_rst_reply(src,dst,sp,dp,ack,0,TH_RST); else tcp_rst_reply(src,dst,sp,dp,0,seq+pn+((fl&TH_SYN)?1:0)+((fl&TH_FIN)?1:0),TH_RST|TH_ACK); } return; }
    if (s->state==TS_LISTEN){
        if (!(fl&TH_SYN)||(fl&TH_ACK)||(fl&TH_RST)) return;
        if (s->nacc>=8) return;
        struct nsock *c=sock_new(); if(!c) return;
        c->type=SOCK_STREAM; c->lip=dst; c->lport=dp; c->rip=src; c->rport=sp; c->bound=c->connected=1;
        c->rxb=kmalloc(RXCAP); c->txb=kmalloc(TXCAP); if(!c->rxb||!c->txb){ sock_free(c); return; }
        c->iss=rnd32(); c->snd_una=c->iss; c->snd_nxt=c->iss+1; c->tx_base=c->iss+1; c->rcv_nxt=seq+1; c->snd_wnd=wnd; c->parent=s;
        c->state=TS_SYN_RCVD; c->rto_at=ticks+100;
        tcp_send_seg(c,c->iss,c->rcv_nxt,TH_SYN|TH_ACK,NULL,0,1);
        return;
    }
    if (fl&TH_RST){
        if (s->state==TS_SYN_SENT){ if (!(fl&TH_ACK)||ack!=s->iss+1) return; s->err=ECONNREFUSED; }
        else s->err=104;
        s->state=TS_CLOSED; wakeup(s); wakeup(&poll_chan); return;
    }
    if (s->state==TS_SYN_SENT){
        if ((fl&TH_SYN)&&(fl&TH_ACK)&&ack==s->iss+1){
            s->rcv_nxt=seq+1; s->snd_una=ack; s->snd_wnd=wnd; s->state=TS_ESTAB; s->retries=0;
            tcp_ack_now(s); wakeup(s);
        }
        return;
    }
    if (fl&TH_ACK){
        if (s->state==TS_SYN_RCVD && ack==s->iss+1){
            s->snd_una=ack; s->state=TS_ESTAB; s->snd_wnd=wnd;
            if (s->parent && s->parent->nacc<8){ s->parent->acc[s->parent->nacc++]=s; wakeup(s->parent); }
        }
        if ((int32_t)(ack-s->snd_una)>0 && (int32_t)(ack-s->snd_nxt)<=0){
            uint32_t acked_data=ack-s->tx_base;
            int fin_acked = s->fin_sent && ack==s->fin_seq+1;
            if (fin_acked) acked_data--;
            if ((int32_t)acked_data>0){
                if (acked_data>s->txn) acked_data=s->txn;
                s->txh=(s->txh+acked_data)%TXCAP; s->txn-=acked_data; s->tx_base+=acked_data; wakeup(s);
            }
            s->snd_una=ack; s->retries=0; s->rto_at = (s->snd_una==s->snd_nxt)?0:ticks+100;
            if (fin_acked){
                if (s->state==TS_FIN1) s->state=TS_FIN2;
                else if (s->state==TS_CLOSING){ s->state=TS_TIME_WAIT; s->tw_at=ticks+200; }
                else if (s->state==TS_LAST_ACK) s->state=TS_CLOSED;
            }
        }
        s->snd_wnd=wnd;
    }
    int need_ack=0;
    if (pn>0 && (s->state==TS_ESTAB||s->state==TS_FIN1||s->state==TS_FIN2)){
        if (seq==s->rcv_nxt){
            uint32_t room=RXCAP-s->rxn; int n=pn<(int)room?pn:(int)room;
            for (int i=0;i<n;i++) s->rxb[(s->rxh+s->rxn+i)%RXCAP]=pl[i];
            s->rxn+=n; s->rcv_nxt+=n; seq+=n; wakeup(s); wakeup(&poll_chan);
            if (n<pn) fl&=~TH_FIN;
        }
        need_ack=1;
    } else if (pn>0) need_ack=1;
    if ((fl&TH_FIN) && seq==s->rcv_nxt && !s->fin_rcvd){
        s->rcv_nxt++; s->fin_rcvd=1; need_ack=1; wakeup(s); wakeup(&poll_chan);
        switch (s->state){
        case TS_ESTAB: s->state=TS_CLOSE_WAIT; break;
        case TS_FIN1: s->state=(s->snd_una==s->snd_nxt)?TS_TIME_WAIT:TS_CLOSING; s->tw_at=ticks+200; break;
        case TS_FIN2: s->state=TS_TIME_WAIT; s->tw_at=ticks+200; break;
        default: break;
        }
    }
    if (need_ack) tcp_ack_now(s);
    tcp_output(s);
}
static void tcp_timers(void){
    for (int i=0;i<MAXS;i++){
        struct nsock *s=&socks[i]; if(!s->used||s->type!=SOCK_STREAM) continue;
        if (s->state==TS_TIME_WAIT && (int32_t)(ticks-s->tw_at)>=0) s->state=TS_CLOSED;
        if (s->rto_at && (int32_t)(ticks-s->rto_at)>=0){
            if (++s->retries>8){ s->err=110; s->state=TS_CLOSED; s->rto_at=0; wakeup(s); wakeup(&poll_chan); }
            else {
                s->rto_at=ticks+(100<<(s->retries>4?4:s->retries));
                if (s->state==TS_SYN_SENT) tcp_send_seg(s,s->iss,0,TH_SYN,NULL,0,1);
                else if (s->state==TS_SYN_RCVD) tcp_send_seg(s,s->iss,s->rcv_nxt,TH_SYN|TH_ACK,NULL,0,1);
                else { s->snd_nxt=s->tx_base; if (s->fin_sent){ s->fin_sent=0; } tcp_output(s); }
            }
        }
        if (s->orphan && s->state==TS_CLOSED && !s->refs){ sock_free(s); }
    }
}

/* ----- UDP / raw ----- */
static void queue_pkt(struct nsock *s, uint32_t src, uint16_t sport, const uint8_t *d, int len){
    if (s->qn>=64) return;
    struct pkt *k=kmalloc(sizeof *k+len); if(!k) return; k->next=NULL; k->src=src; k->sport=sport; k->len=len; memcpy(k->data,d,len);
    if (s->qt) s->qt->next=k; else s->q=k; s->qt=k; s->qn++; wakeup(s); wakeup(&poll_chan);
}
static void udp_input(uint32_t src, uint32_t dst, const uint8_t *u, int len){
    if (len<8) return;
    uint16_t sp=(u[0]<<8)|u[1], dp=(u[2]<<8)|u[3]; int ul=(u[4]<<8)|u[5];
    if (ul>len||ul<8) return;
    if (u[6]||u[7]){ if (csum(u,ul,pseudo_sum(src,dst,17,ul))!=0) return; }
    int matched=0;
    for (int i=0;i<MAXS;i++){
        struct nsock *s=&socks[i];
        if (s->used && s->type==SOCK_DGRAM && s->lport==dp && (!s->connected || (s->rip==src && s->rport==sp)))
            { queue_pkt(s,src,sp,u+8,ul-8); matched++; }
    }
    if (net_trace) klogf("[udp] rx %u.%u.%u.%u:%u -> :%u len %d, %d socket(s) matched\n",src>>24,(src>>16)&255,(src>>8)&255,src&255,sp,dp,ul-8,matched);
}
static void icmp_input(uint32_t src, uint32_t dst, const uint8_t *ip, int iplen, const uint8_t *ic, int len){
    if (len<8) return;
    if (ic[0]==8){
        uint8_t r[1500]; if (len>1480) return; memcpy(r,ic,len); r[0]=0; r[2]=r[3]=0;
        uint16_t c=csum(r,len,0); r[2]=c>>8; r[3]=c&0xFF;
        ip_output(dst,src,1,r,len); return;
    }
    for (int i=0;i<MAXS;i++){
        struct nsock *s=&socks[i];
        if (s->used && s->type==SOCK_DGRAM && s->proto==1 && s->bound && ic[0]==0 && len>=8 && (uint16_t)((ic[4]<<8)|ic[5])==s->lport) queue_pkt(s,src,0,ic,len);   /* echo reply for a ping socket */
    }
}
static void ip_input(const uint8_t *p, int len, int from_lo){
    (void)from_lo;
    if (len<20 || (p[0]>>4)!=4) return;
    int hl=(p[0]&15)*4; int tl=(p[2]<<8)|p[3];
    if (hl<20||tl>len||tl<hl) return;
    if (csum(p,hl,0)!=0) return;
    if ((p[6]&0x3F)||p[7]) return;                      /* fragments unsupported */
    uint32_t src, dst; memcpy(&src,p+12,4); memcpy(&dst,p+16,4); src=ntohl(src); dst=ntohl(dst);
    if (dst!=my_ip && (dst>>24)!=127 && dst!=0xFFFFFFFF && dst!=(my_ip|~my_mask)) return;
    const uint8_t *pl=p+hl; int pn=tl-hl;
    for (int i=0;i<MAXS;i++){                           /* raw IP sockets get a copy of every packet of their protocol */
        struct nsock *rs=&socks[i];
        if (rs->used && rs->fam==0 && rs->type==SOCK_RAW && rs->proto==p[9] && rs->proto!=255 && (!rs->lip || rs->lip==dst)) queue_pkt(rs,src,0,p,tl);
    }
    switch (p[9]){
    case 1: icmp_input(src,dst,p,tl,pl,pn); break;
    case 6: tcp_input(src,dst,pl,pn); break;
    case 17: udp_input(src,dst,pl,pn); break;
    }
}
static void eth_input(const uint8_t *f, int len){
    if (len<14) return;
    uint16_t type=(f[12]<<8)|f[13];
    if (type==ETH_ARP) arp_input(f+14,len-14);
    else if (type==ETH_IP){
        if (len>=14+20+8+240 && f[23]==17){ int ihl=(f[14]&0xF)*4; const uint8_t *u=f+14+ihl; if (((u[2]<<8)|u[3])==68){ dhcp_input(u+8,len-14-ihl-8); return; } }
        if (len>=34){ uint32_t sip; memcpy(&sip,f+26,4); sip=ntohl(sip); if ((sip&my_mask)==(my_ip&my_mask)) arp_learn(sip,f+6); else arp_learn(my_gw,f+6); }
        ip_input(f+14,len-14,0);
    }
}
static void rx_cb(const uint8_t *f, int len){
    rx_packets++; rx_bytes+=len;
    if (len>=14){ int pt=(f[0]&1)?((f[0]==0xFF&&f[1]==0xFF&&f[2]==0xFF)?1:2):(memcmp(f,my_mac,6)?3:0); packet_tap(f,len,pt,2); }
    eth_input(f,len);
}
static void nic_poll(void){
    if (nic_ok) nic_rx_poll(rx_cb);
    while (lo_head){ struct pkt *k=lo_head; lo_head=k->next; if(!lo_head) lo_tail=NULL; ip_input(k->data,k->len,1); kfree(k); }
}
static void net_thread(void){
    for (;;){
        nic_poll(); dhcp_tick(); tcp_timers();
        current->wake_tick=ticks+2; sleep_on(&nic_chan); current->wake_tick=0;
    }
}
void net_init(void){
    int irq=-1;
    if (nic_probe(my_mac,&irq,&nic_name)==0){
        nic_ok=1; nic_irq=irq;
        if (irq>=0) irq_install(irq,nic_irq_handler);
        klogf("[net] %s up: mac %02x:%02x:%02x:%02x:%02x:%02x irq %d, static fallback 10.0.2.15/24 gw 10.0.2.2, DHCP will be tried\n",nic_name,
              my_mac[0],my_mac[1],my_mac[2],my_mac[3],my_mac[4],my_mac[5],irq);
    } else klogf("[net] no supported NIC found (loopback only)\n");
    task_kthread(net_thread,"knet");
}

/* ------------------------------- file ops ------------------------------- */
int net_recvfrom(struct file *f, void *buf, int len, uint32_t addr, uint32_t lenp);
int net_sendto(struct file *f, const void *buf, int len, uint32_t addr, int alen);
static int ns_read(struct file *f, void *b, size_t n);
static int ns_write(struct file *f, const void *b, size_t n);
static int ns_poll(struct file *f);
static int ns_ioctl(struct file *f, uint32_t c, uint32_t a);
static void ns_close(struct file *f);
static const struct fops ns_ops={ns_read,ns_write,ns_ioctl,ns_poll,ns_close};
static struct nsock *S(struct file *f){ return f->priv; }
int net_is_net(struct file *f){ return f->ops==&ns_ops; }

int net_socket(int dom, int type, int proto, struct file **out){
    int t=type&0xF; int fam=(dom==17)?17:(dom==16)?16:0;
    if (fam==17){ if ((t!=SOCK_RAW && t!=SOCK_DGRAM)) return -94; if (!cred_is_root()) return -EPERM; }
    else if (fam==16){ if ((t!=SOCK_RAW && t!=SOCK_DGRAM) || proto!=0) return -93; }          /* NETLINK_ROUTE only */
    else {
        if (t!=SOCK_STREAM && t!=SOCK_DGRAM && t!=SOCK_RAW) return -94;
        if (t==SOCK_RAW && (proto<0 || proto>255)) return -93;
        if (t==SOCK_RAW && !cred_is_root()) return -EPERM;              /* raw sockets are for root; everybody else uses ICMP "ping" datagram sockets */
    }
    struct nsock *s=sock_new(); if(!s) return -ENOMEM;
    s->type=t; s->proto=proto; s->fam=fam;
    if (fam==17) s->pproto=ntohs((uint16_t)proto);
    if (fam==0 && t==SOCK_RAW && proto==255) s->hdrincl=1;               /* IPPROTO_RAW: the caller supplies the IP header */
    if (t==SOCK_STREAM && fam==0){ s->rxb=kmalloc(RXCAP); s->txb=kmalloc(TXCAP); if(!s->rxb||!s->txb){ sock_free(s); return -ENOMEM; } }
    struct file *f=file_alloc(); if(!f){ sock_free(s); return -ENOMEM; }
    f->ops=&ns_ops; f->priv=s; f->flags=O_RDWR; *out=f; return 0;
}
static int getsin(uint32_t addr, int len, uint32_t *ip, uint16_t *port){
    if (len<8 || !uptr_ok((void*)addr,8)) return -EFAULT;
    if (*(uint16_t*)addr!=2) return -EAFNOSUPPORT;
    *port=ntohs(*(uint16_t*)(addr+2)); *ip=ntohl(*(uint32_t*)(addr+4)); return 0;
}
static void putsin(uint32_t addr, uint32_t lenp, uint32_t ip, uint16_t port){
    if (!addr||!lenp||!uptr_ok((void*)lenp,4)||*(uint32_t*)lenp<16||!uptr_ok((void*)addr,16)) return;
    memset((void*)addr,0,16); *(uint16_t*)addr=2; *(uint16_t*)(addr+2)=htons(port); *(uint32_t*)(addr+4)=htonl(ip); *(uint32_t*)lenp=16;
}
int net_bind(struct file *f, uint32_t addr, int len){
    struct nsock *s=S(f);
    if (s->fam==17){                                        /* sockaddr_ll: family, protocol, ifindex */
        if (len<12 || !uptr_ok((void*)addr,12)) return -EFAULT;
        uint16_t pr=ntohs(*(uint16_t*)(addr+2)); int ix=*(int*)(addr+4);
        if (pr) s->pproto=pr;
        if (ix<0 || ix>2) return -ENODEV;
        s->ifindex=ix; return 0;
    }
    if (s->fam==16){                                        /* sockaddr_nl */
        if (len<12 || !uptr_ok((void*)addr,12)) return -EFAULT;
        uint32_t pid=*(uint32_t*)(addr+4); s->nlpid=pid?pid:(uint32_t)current->tgid; return 0;
    }
    uint32_t ip; uint16_t port; int r=getsin(addr,len,&ip,&port); if(r) return r;
    if (s->bound) return -EINVAL;
    if (port && port<1024 && !cred_is_root()) return -EACCES;       /* privileged ports */
    if (!port) port=alloc_port();
    else for (int i=0;i<MAXS;i++) if (socks[i].used && &socks[i]!=s && socks[i].type==s->type && socks[i].lport==port && socks[i].state!=TS_TIME_WAIT) return -EADDRINUSE;
    s->lip=ip; s->lport=port; s->bound=1; return 0;
}
int net_listen(struct file *f, int backlog){ (void)backlog; struct nsock *s=S(f); if (s->type!=SOCK_STREAM||!s->bound) return -EINVAL; s->state=TS_LISTEN; return 0; }
int net_connect(struct file *f, uint32_t addr, int len){
    struct nsock *s=S(f); uint32_t ip; uint16_t port; int r=getsin(addr,len,&ip,&port); if(r) return r;
    if (!s->bound){ s->lport=alloc_port(); s->bound=1; }
    s->rip=ip; s->rport=port; s->connected=1;
    if (!s->lip || s->lip==0) s->lip = is_local(ip) ? ((ip>>24)==127?ip:my_ip) : my_ip;
    if (s->type!=SOCK_STREAM) return 0;
    if (s->state==TS_ESTAB) return -EISCONN;
    if (s->state==TS_SYN_SENT) return -114;
    s->iss=rnd32(); s->snd_una=s->iss; s->snd_nxt=s->iss+1; s->tx_base=s->iss+1; s->state=TS_SYN_SENT; s->rto_at=ticks+100; s->retries=0;
    tcp_send_seg(s,s->iss,0,TH_SYN,NULL,0,1);
    if (f->flags&O_NONBLOCK) return -115;
    uint32_t fl=irq_save();
    while (s->state==TS_SYN_SENT){ if (sig_pending(current)){ irq_restore(fl); return -EINTR; } sleep_on(s); }
    irq_restore(fl);
    if (s->state!=TS_ESTAB){ int e=s->err?s->err:ECONNREFUSED; s->err=0; return -e; }
    return 0;
}
int net_accept(struct file *f, struct file **out, uint32_t addr, uint32_t lenp){
    struct nsock *l=S(f); if (l->state!=TS_LISTEN) return -EINVAL;
    uint32_t fl=irq_save();
    while (!l->nacc){
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(l);
    }
    struct nsock *c=l->acc[0]; for (int i=1;i<l->nacc;i++) l->acc[i-1]=l->acc[i]; l->nacc--; irq_restore(fl);
    c->parent=NULL;
    struct file *nf=file_alloc(); if(!nf) return -ENOMEM; nf->ops=&ns_ops; nf->priv=c; nf->flags=O_RDWR; *out=nf;
    putsin(addr,lenp,c->rip,c->rport); return 0;
}
int net_name(struct file *f, int peer, uint32_t addr, uint32_t lenp){
    struct nsock *s=S(f);
    if (s->fam==17){ if (addr&&lenp&&uptr_ok((void*)lenp,4)&&*(uint32_t*)lenp>=20&&uptr_ok((void*)addr,20)){ uint8_t *a=(uint8_t*)addr; memset(a,0,20); *(uint16_t*)a=17; *(uint16_t*)(a+2)=htons(s->pproto); *(int*)(a+4)=s->ifindex; *(uint16_t*)(a+8)=1; a[11]=6; *(uint32_t*)lenp=20; } return 0; }
    if (s->fam==16){ if (addr&&lenp&&uptr_ok((void*)lenp,4)&&*(uint32_t*)lenp>=12&&uptr_ok((void*)addr,12)){ memset((void*)addr,0,12); *(uint16_t*)addr=16; *(uint32_t*)(addr+4)=s->nlpid?s->nlpid:(uint32_t)current->tgid; *(uint32_t*)lenp=12; } return 0; }
    putsin(addr,lenp,peer?s->rip:(s->lip?s->lip:my_ip),peer?s->rport:s->lport); return 0;
}
int net_sockopt(struct file *f, int set, int level, int opt, uint32_t val, uint32_t lenp){
    struct nsock *s=S(f);
    if (set && level==0 && opt==3){ if (val && uptr_ok((void*)val,4)) s->hdrincl=*(int*)val!=0; return 0; }              /* IP_HDRINCL */
    if (set && level==1 && opt==26) return -92;                                                                          /* SO_ATTACH_FILTER: no in-kernel BPF, libpcap filters in user space */
    if (level==263){                                                                                                     /* SOL_PACKET */
        if (opt==10){ if (!set) return -92; int v=(val&&uptr_ok((void*)val,4))?*(int*)val:0; return v==1?0:-EINVAL; }          /* PACKET_VERSION: TPACKET_V2 (= 1; V1 = 0, V3 = 2) only */
        if (opt==11 && !set){                                                                                           /* PACKET_HDRLEN(version) */
            if (!val||!uptr_ok((void*)val,4)) return -EFAULT; if (*(int*)val!=1) return -EINVAL; *(int*)val=52; if (lenp&&uptr_ok((void*)lenp,4)) *(uint32_t*)lenp=4; return 0; }
        if (opt==5 && set){                                                                                              /* PACKET_RX_RING(tpacket_req) */
            if (s->fam!=17) return -ENOPROTOOPT; if (!val||!uptr_ok((void*)val,16)) return -EFAULT;
            uint32_t *rq=(uint32_t*)val; uint32_t bs=rq[0], bn=rq[1], fs=rq[2], fn=rq[3];
            if (s->ring_raw){ kfree(s->ring_raw); s->ring_raw=NULL; s->ring=NULL; }
            if (!bn && !fn) return 0;                                                                                    /* tear down */
            if (!bs || (bs&4095) || fs<TP_MAC+64 || (fs&15) || fs>bs || bs/fs*bn!=fn || (uint64_t)bs*bn>(8u<<20)) return -EINVAL;
            uint32_t total=bs*bn; uint8_t *raw=kzalloc(total+PAGE_SIZE); if(!raw) return -ENOMEM;
            s->ring_raw=raw; s->ring=(uint8_t*)(((uint32_t)raw+PAGE_SIZE-1)&~(PAGE_SIZE-1)); s->ring_len=total; s->ring_frames=fn; s->ring_fsize=fs; s->ring_head=0;
            if (s->q){ while (s->q){ struct pkt *k=s->q; s->q=k->next; kfree(k); } s->qt=NULL; s->qn=0; }
            return 0; }
        if (opt==6 && set) return -92;
        if (!set && opt==6){ if (val&&lenp&&uptr_ok((void*)val,8)&&uptr_ok((void*)lenp,4)){ ((uint32_t*)val)[0]=s->tp_packets; ((uint32_t*)val)[1]=s->tp_drops; s->tp_packets=0; s->tp_drops=0; *(uint32_t*)lenp=8; } return 0; }   /* PACKET_STATISTICS */
        if (opt==13 && set) return -92;                                                                                  /* TX_RING: not supported */
        return 0;                                                                                                        /* ADD/DROP_MEMBERSHIP, AUXDATA, ORIGDEV, RESERVE, TIMESTAMP: accepted */
    }
    if (!set && level==1 && opt==4){ if (val&&lenp&&uptr_ok((void*)val,4)&&uptr_ok((void*)lenp,4)){ *(int*)val=s->err; s->err=0; *(uint32_t*)lenp=4; } return 0; }
    if (!set && level==1 && opt==3){ if (val&&lenp&&uptr_ok((void*)val,4)&&uptr_ok((void*)lenp,4)){ *(int*)val=s->type; *(uint32_t*)lenp=4; } return 0; }
    return 0;
}

/* ============================ AF_PACKET (link-layer sockets) ============================ */
/* ifindex 1 = lo, 2 = eth0. SOCK_RAW sockets see and send whole Ethernet frames, SOCK_DGRAM ones the payload only. */
/* TPACKET_V2 frame: 32-byte tpacket2_hdr, sockaddr_ll at +32, Ethernet frame at tp_mac (+64). Status 0 = kernel owns it, 1 = user. */
static void ring_put(struct nsock *s, const uint8_t *f, int len, uint16_t et, int pkttype, int ifindex){
    uint8_t *fr=s->ring+(size_t)s->ring_head*s->ring_fsize;
    if (*(volatile uint32_t*)fr!=0){ s->tp_drops++; return; }               /* user has not released this frame yet */
    uint32_t room=s->ring_fsize-TP_MAC; uint32_t sn=(uint32_t)len<room?(uint32_t)len:room;
    memcpy(fr+TP_MAC,f,sn);
    uint8_t *sl=fr+32; memset(sl,0,20); *(uint16_t*)sl=17; *(uint16_t*)(sl+2)=htons(et); *(int*)(sl+4)=ifindex; *(uint16_t*)(sl+8)=(ifindex==1)?772:1; sl[10]=(uint8_t)pkttype; sl[11]=6; memcpy(sl+12,f+6,6);
    *(uint32_t*)(fr+4)=(uint32_t)len; *(uint32_t*)(fr+8)=sn; *(uint16_t*)(fr+12)=TP_MAC; *(uint16_t*)(fr+14)=TP_MAC+14;
    *(uint32_t*)(fr+16)=unix_now(); *(uint32_t*)(fr+20)=(ticks%100)*10000000u; *(uint32_t*)(fr+24)=0;
    *(volatile uint32_t*)fr=1;                                                /* TP_STATUS_USER: publish last */
    s->ring_head=(s->ring_head+1)%s->ring_frames; s->tp_packets++;
    wakeup(s); wakeup(&poll_chan);
}
static void packet_tap(const uint8_t *f, int len, int pkttype, int ifindex){
    if (len<14) return;
    uint16_t et=(f[12]<<8)|f[13];
    for (int i=0;i<MAXS;i++){
        struct nsock *s=&socks[i];
        if (!s->used || s->fam!=17) continue;
        if (s->pproto!=3 && s->pproto!=et) continue;                         /* 3 = ETH_P_ALL */
        if (s->ifindex && s->ifindex!=ifindex) continue;
        if (s->ring){ ring_put(s,f,len,et,pkttype,ifindex); continue; }
        queue_pkt(s,((uint32_t)et<<16)|((uint32_t)pkttype<<8)|(uint32_t)ifindex,0,f,len);
    }
}
static int packet_send(struct nsock *s, const void *buf, int len, uint32_t addr, int alen){
    int ifx=s->ifindex; uint16_t proto=(s->pproto==3)?0:s->pproto; uint8_t dmac[6]={0,0,0,0,0,0};
    if (addr){
        if (alen<12 || !uptr_ok((void*)addr,alen<20?alen:20)) return -EFAULT;
        const uint8_t *a=(const uint8_t*)addr;
        if (*(uint16_t*)a!=17) return -EAFNOSUPPORT;
        uint16_t pr=ntohs(*(uint16_t*)(a+2)); if (pr) proto=pr;
        int ix=*(int*)(a+4); if (ix) ifx=ix;
        if (alen>=20 && a[11]>=6) memcpy(dmac,a+12,6);
    }
    if (ifx<1 || ifx>2) return -ENODEV;
    if (len>1514 || len<=0) return -90;
    uint8_t fr[1600]; const uint8_t *frame; int fl;
    if (s->type==SOCK_RAW){ if (len<14) return -EINVAL; frame=buf; fl=len; }
    else {
        if (!proto) return -EINVAL;
        memcpy(fr,dmac,6); memcpy(fr+6,my_mac,6); fr[12]=proto>>8; fr[13]=proto&0xFF; memcpy(fr+14,buf,len); frame=fr; fl=len+14;
    }
    if (ifx==1){                                         /* loopback: only IPv4 makes sense there */
        if (fl>14 && ((frame[12]<<8)|frame[13])==0x0800) lo_inject(frame+14,fl-14);
        return len;
    }
    if (!nic_ok) return -ENODEV;
    nic_send(frame,fl); return len;
}
static void putsll(uint32_t addr, uint32_t lenp, struct pkt *k){
    if (!addr||!lenp||!uptr_ok((void*)lenp,4)||*(uint32_t*)lenp<20||!uptr_ok((void*)addr,20)) return;
    uint8_t *a=(uint8_t*)addr; memset(a,0,20);
    *(uint16_t*)a=17; *(uint16_t*)(a+2)=htons((uint16_t)(k->src>>16)); *(int*)(a+4)=(int)(k->src&0xFF);
    *(uint16_t*)(a+8)=((k->src&0xFF)==1)?772:1; a[10]=(uint8_t)((k->src>>8)&0xFF); a[11]=6; memcpy(a+12,k->data+6,6);
    *(uint32_t*)lenp=20;
}

/* ============================ AF_NETLINK / NETLINK_ROUTE ============================ */
/* Enough of rtnetlink for getifaddrs(), if_nameindex(), `ip`, and route lookups (nmap): link/address/route dumps and RTM_GETROUTE. */
static uint8_t nlb[4096]; static int nll;
static void nl16(int o, uint16_t v){ memcpy(nlb+o,&v,2); }
static void nl32(int o, uint32_t v){ memcpy(nlb+o,&v,4); }
static int nl_begin(uint16_t type, uint16_t flags, uint32_t seq, uint32_t pid, int payload){
    int o=nll; if (o+16+payload>(int)sizeof nlb) return -1;
    memset(nlb+o,0,16+payload); nl16(o+4,type); nl16(o+6,flags); nl32(o+8,seq); nl32(o+12,pid); nll+=16+payload; return o;
}
static void nl_attr(uint16_t type, const void *d, int dl){
    int o=nll, sz=(4+dl+3)&~3; if (o+sz>(int)sizeof nlb) return;
    memset(nlb+o,0,sz); nl16(o,(uint16_t)(4+dl)); nl16(o+2,type); memcpy(nlb+o+4,d,dl); nll+=sz;
}
static void nl_end(int m){ nl32(m,(uint32_t)(nll-m)); }
static int prefix_len(uint32_t mask){ int n=0; while (mask&0x80000000u){ n++; mask<<=1; } return n; }
static void nl_link(int idx, uint16_t fl, uint32_t seq, uint32_t pid){
    int lo=(idx==1);
    int m=nl_begin(16,fl,seq,pid,16); if (m<0) return;           /* RTM_NEWLINK */
    nl16(m+16+2,lo?772:1); nl32(m+16+4,(uint32_t)idx);
    nl32(m+16+8, lo?(1|8|0x40):(1|2|0x40|0x1000));              /* UP|LOOPBACK|RUNNING  /  UP|BROADCAST|RUNNING|MULTICAST */
    nl32(m+16+12,0xFFFFFFFFu);
    uint8_t z[6]={0,0,0,0,0,0}, bc[6]={0xff,0xff,0xff,0xff,0xff,0xff};
    nl_attr(1,lo?z:my_mac,6); nl_attr(2,lo?z:bc,6); nl_attr(3,lo?"lo":"eth0",lo?3:5);
    uint32_t mtu=lo?65536:1500; nl_attr(4,&mtu,4); uint8_t op=lo?0:6; if (!lo) op=6; else op=0; nl_attr(16,&op,1);
    nl_end(m);
}
static void nl_addr(int idx, uint16_t fl, uint32_t seq, uint32_t pid){
    int lo=(idx==1); uint32_t ip=htonl(lo?0x7F000001u:my_ip), bcast=htonl(lo?0:(my_ip|~my_mask));
    int m=nl_begin(20,fl,seq,pid,8); if (m<0) return;           /* RTM_NEWADDR */
    nlb[m+16]=2; nlb[m+17]=(uint8_t)(lo?8:prefix_len(my_mask)); nlb[m+19]=lo?254:0; nl32(m+16+4,(uint32_t)idx);
    nl_attr(1,&ip,4); nl_attr(2,&ip,4); nl_attr(3,lo?"lo":"eth0",lo?3:5); if (!lo) nl_attr(4,&bcast,4);
    nl_end(m);
}
static void nl_route(uint16_t fl, uint32_t seq, uint32_t pid, uint32_t dst, int dlen, int oif, uint32_t gw, uint32_t pref, int proto, int scope, int type){
    int m=nl_begin(24,fl,seq,pid,12); if (m<0) return;           /* RTM_NEWROUTE */
    nlb[m+16]=2; nlb[m+17]=(uint8_t)dlen; nlb[m+20]=254; nlb[m+21]=(uint8_t)proto; nlb[m+22]=(uint8_t)scope; nlb[m+23]=(uint8_t)type;
    uint32_t t=254; nl_attr(15,&t,4);
    if (dlen){ uint32_t d=htonl(dst); nl_attr(1,&d,4); }
    nl_attr(4,&oif,4);
    if (pref){ uint32_t pf=htonl(pref); nl_attr(7,&pf,4); }
    if (gw){ uint32_t g=htonl(gw); nl_attr(5,&g,4); }
    nl_end(m);
}
static int nl_send(struct nsock *s, const uint8_t *req, int len){
    if (len<16) return -EINVAL;
    uint16_t type=*(const uint16_t*)(req+4), flags=*(const uint16_t*)(req+6); uint32_t seq=*(const uint32_t*)(req+8);
    uint32_t pid=s->nlpid?s->nlpid:(uint32_t)current->tgid; int dump=(flags&0x300)==0x300;
    nll=0; int ok=1, err=0;
    int nifs=nic_ok?2:1;
    if (type==18 && dump){ for (int i=1;i<=nifs;i++) nl_link(i,2,seq,pid); }                       /* RTM_GETLINK */
    else if (type==22 && dump){ for (int i=1;i<=nifs;i++) nl_addr(i,2,seq,pid); }                  /* RTM_GETADDR */
    else if (type==26 && dump){                                                                    /* RTM_GETROUTE dump */
        if (nic_ok){
            if (my_gw) nl_route(2,seq,pid,0,0,2,my_gw,0,3,0,1);
            nl_route(2,seq,pid,my_ip&my_mask,prefix_len(my_mask),2,0,my_ip,2,253,1);
        }
        nl_route(2,seq,pid,0x7F000000u,8,1,0,0x7F000001u,2,253,2);
    }
    else if (type==26){                                                                            /* route lookup for one destination */
        uint32_t dst=0; int have=0;
        for (int o=28; o+4<=len; ){ uint16_t al=*(const uint16_t*)(req+o), at=*(const uint16_t*)(req+o+2); if (al<4||o+al>len) break;
            if (at==1 && al>=8){ memcpy(&dst,req+o+4,4); dst=ntohl(dst); have=1; } o+=(al+3)&~3; }
        if (!have) { ok=0; err=-EINVAL; }
        else if (is_local(dst)) nl_route(0,seq,pid,dst,32,1,0,dst,2,254,2);
        else if (!nic_ok) { ok=0; err=-101; }                                                       /* ENETUNREACH */
        else if ((dst&my_mask)==(my_ip&my_mask)) nl_route(0,seq,pid,dst,32,2,0,my_ip,2,253,1);
        else nl_route(0,seq,pid,dst,32,2,my_gw,my_ip,3,0,1);
    }
    else { ok=0; err=-95; }                                                                        /* EOPNOTSUPP */
    if (ok && dump){ int m=nl_begin(3,2,seq,pid,4); if (m>=0) nl_end(m); }                         /* NLMSG_DONE */
    else if (!ok || (flags&4)){                                                                    /* NLMSG_ERROR: errno or ACK */
        if (!ok) nll=0;
        int m=nl_begin(2,0,seq,pid,20); if (m>=0){ nl32(m+16,(uint32_t)(ok?0:err)); memcpy(nlb+m+20,req,16); nl_end(m); }
    }
    if (nll) queue_pkt(s,0,0,nlb,nll);
    return len;
}
static void putnl(uint32_t addr, uint32_t lenp){
    if (!addr||!lenp||!uptr_ok((void*)lenp,4)||*(uint32_t*)lenp<12||!uptr_ok((void*)addr,12)) return;
    memset((void*)addr,0,12); *(uint16_t*)addr=16; *(uint32_t*)lenp=12;
}
static int tcp_wait_readable(struct file *f, struct nsock *s){
    uint32_t fl=irq_save();
    while (!s->rxn){
        if (s->fin_rcvd || s->state==TS_CLOSED){ irq_restore(fl); if (s->err && !s->fin_rcvd){ int e=s->err; s->err=0; return -e; } return 0; }
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(s);
    }
    irq_restore(fl); return 1;
}
static int ns_read(struct file *f, void *b, size_t n){ return net_recvfrom(f,b,(int)n,0,0); }
static int ns_write(struct file *f, const void *b, size_t n){ return net_sendto(f,b,(int)n,0,0); }
int net_recvfrom(struct file *f, void *buf, int len, uint32_t addr, uint32_t lenp){
    struct nsock *s=S(f);
    if (s->type==SOCK_STREAM){
        if (s->state==TS_LISTEN||s->state==TS_SYN_SENT||(s->state==TS_CLOSED&&!s->rxn&&!s->err&&!s->fin_rcvd&&!s->connected)) return -ENOTCONN;
        int r=tcp_wait_readable(f,s); if (r<=0) return r;
        uint32_t uf=irq_save();
        int n=len<(int)s->rxn?len:(int)s->rxn; uint8_t *o=buf;
        for (int i=0;i<n;i++) o[i]=s->rxb[(s->rxh+i)%RXCAP];
        s->rxh=(s->rxh+n)%RXCAP; s->rxn-=n;
        if (s->state==TS_ESTAB||s->state==TS_FIN1||s->state==TS_FIN2) { if (RXCAP-s->rxn>=4096 && RXCAP-s->rxn-n<4096) tcp_ack_now(s); }
        irq_restore(uf);
        putsin(addr,lenp,s->rip,s->rport); return n;
    }
    uint32_t fl=irq_save();
    while (!s->q){
        if (f->flags&O_NONBLOCK){ irq_restore(fl); return -EAGAIN; }
        if (sig_pending(current)){ irq_restore(fl); return -EINTR; }
        sleep_on(s);
    }
    struct pkt *k=s->q; s->q=k->next; if(!s->q) s->qt=NULL; s->qn--; irq_restore(fl);
    int off=(s->fam==17 && s->type==SOCK_DGRAM)?14:0;       /* SOCK_DGRAM packet sockets hand out the payload only */
    int avail=k->len-off; int n=avail<len?avail:len; memcpy(buf,k->data+off,n);
    if (s->fam==17) putsll(addr,lenp,k); else if (s->fam==16) putnl(addr,lenp); else putsin(addr,lenp,k->src,k->sport);
    kfree(k); return n;
}
int net_sendto(struct file *f, const void *buf, int len, uint32_t addr, int alen){
    struct nsock *s=S(f);
    if (s->fam==17) return packet_send(s,buf,len,addr,alen);
    if (s->fam==16) return nl_send(s,buf,len);
    if (s->type==SOCK_STREAM){
        if (s->state==TS_SYN_SENT||s->state==TS_SYN_RCVD||s->state==TS_LISTEN) return -ENOTCONN;
        if (s->state!=TS_ESTAB && s->state!=TS_CLOSE_WAIT){ return s->err?-s->err:-EPIPE; }
        const uint8_t *p=buf; int done=0;
        while (done<len){
            uint32_t fl=irq_save();
            while (s->txn>=TXCAP){
                if (s->state!=TS_ESTAB && s->state!=TS_CLOSE_WAIT){ irq_restore(fl); return done?done:-EPIPE; }
                if (f->flags&O_NONBLOCK){ irq_restore(fl); return done?done:-EAGAIN; }
                if (sig_pending(current)){ irq_restore(fl); return done?done:-EINTR; }
                sleep_on(s);
            }
            int room=TXCAP-s->txn, n=len-done<room?len-done:room;
            for (int i=0;i<n;i++) s->txb[(s->txh+s->txn+i)%TXCAP]=p[done+i];
            s->txn+=n; done+=n; tcp_output(s); irq_restore(fl);
        }
        return done;
    }
    uint32_t dip; uint16_t dport;
    if (addr){ int r=getsin(addr,alen,&dip,&dport); if(r) return r; }
    else if (s->connected){ dip=s->rip; dport=s->rport; } else return -89;
    if (s->type==SOCK_DGRAM && s->proto==1){                        /* unprivileged ICMP echo socket: the kernel owns the identifier */
        if (len<8||len>1480) return -EINVAL;
        uint8_t m[1500]; memcpy(m,buf,len);
        if (m[0]!=8) return -EINVAL;                                /* echo requests only */
        if (!s->bound){ s->lport=alloc_port(); s->bound=1; }
        m[2]=m[3]=0; m[4]=s->lport>>8; m[5]=s->lport&0xFF;
        uint16_t c=csum(m,len,0); m[2]=c>>8; m[3]=c&0xFF;
        return ip_output(is_local(dip)?dip:my_ip,dip,1,m,len)<0?-113:len;
    }
    if (s->type==SOCK_RAW){
        if (s->hdrincl){                                              /* IP_HDRINCL / IPPROTO_RAW: the caller built the IP header */
            if (len<20||len>1500) return -EINVAL;
            uint8_t m[1500]; memcpy(m,buf,len);
            int ihl=(m[0]&15)*4; if ((m[0]>>4)!=4 || ihl<20 || ihl>len) return -EINVAL;
            m[2]=len>>8; m[3]=len&0xFF;                               /* the kernel always writes the total length and checksum */
            uint32_t sip; memcpy(&sip,m+12,4); if (!sip){ uint32_t d2; memcpy(&d2,m+16,4); uint32_t sv=htonl(is_local(ntohl(d2))?ntohl(d2):my_ip); memcpy(m+12,&sv,4); }
            if (!m[4] && !m[5]){ uint16_t id=++ip_id; m[4]=id>>8; m[5]=id&0xFF; }
            if (!m[8]) m[8]=64;
            uint32_t d3; memcpy(&d3,m+16,4); uint32_t dst=ntohl(d3);
            m[10]=m[11]=0; uint16_t c=csum(m,ihl,0); m[10]=c>>8; m[11]=c&0xFF;
            int r=ip_send_packet(m,len,dst); return r<0?r:len;
        }
        if (len<1||len>1480) return -EINVAL;
        uint8_t m[1500]; memcpy(m,buf,len);
        if (s->proto==1 && len>=8 && m[0]==8){ m[2]=m[3]=0; uint16_t c=csum(m,len,0); m[2]=c>>8; m[3]=c&0xFF; }
        int r=ip_output(is_local(dip)?dip:my_ip,dip,s->proto,m,len); return r<0?-113:len;
    }
    if (!s->bound){ s->lport=alloc_port(); s->bound=1; }
    if (len>1472) return -90;
    uint8_t u[1500]; int ul=8+len;
    u[0]=s->lport>>8; u[1]=s->lport&0xFF; u[2]=dport>>8; u[3]=dport&0xFF; u[4]=ul>>8; u[5]=ul&0xFF; u[6]=u[7]=0; memcpy(u+8,buf,len);
    uint32_t src=is_local(dip)?((dip>>24)==127?dip:my_ip):my_ip;
    uint16_t c=csum(u,ul,pseudo_sum(src,dip,17,ul)); if(!c) c=0xFFFF; u[6]=c>>8; u[7]=c&0xFF;
    int r=ip_output(src,dip,17,u,ul); return r<0?r:len;
}
static int ns_poll(struct file *f){
    struct nsock *s=S(f); int m=0;
    if (s->type==SOCK_STREAM){
        if (s->state==TS_LISTEN) return s->nacc?POLLIN:0;
        if (s->rxn||s->fin_rcvd||s->state==TS_CLOSED) m|=POLLIN;
        if (s->state==TS_ESTAB||s->state==TS_CLOSE_WAIT){ if (s->txn<TXCAP) m|=POLLOUT; }
        if (s->state==TS_CLOSED || (s->fin_rcvd&&!s->rxn)) m|=POLLHUP;
        if (s->state==TS_CLOSED && s->err) m|=8;
        return m;
    }
    if (s->ring){                                                    /* readable when any frame is waiting for the user (the reader lags behind our write position) */
        for (uint32_t i=0;i<s->ring_frames;i++) if (*(volatile uint32_t*)(s->ring+(size_t)i*s->ring_fsize)&1) return POLLIN|POLLOUT;
        return POLLOUT;
    }
    return (s->q?POLLIN:0)|POLLOUT;
}
int net_shutdown(struct file *f, int how){
    struct nsock *s=S(f);
    if (s->type!=SOCK_STREAM) return 0;
    if ((how==1||how==2) && (s->state==TS_ESTAB||s->state==TS_CLOSE_WAIT) && !s->fin_pending){
        s->fin_pending=1; s->state=(s->state==TS_ESTAB)?TS_FIN1:TS_LAST_ACK; tcp_output(s);
    }
    return 0;
}
static void ns_close(struct file *f){
    struct nsock *s=S(f);
    s->refs--;
    if (s->type==SOCK_STREAM){
        if (s->state==TS_ESTAB||s->state==TS_CLOSE_WAIT){
            s->fin_pending=1; s->state= s->state==TS_ESTAB?TS_FIN1:TS_LAST_ACK; s->orphan=1; tcp_output(s); return;
        }
        if (s->state==TS_SYN_SENT||s->state==TS_SYN_RCVD||s->state==TS_LISTEN) { s->state=TS_CLOSED; }
        if (s->state==TS_FIN1||s->state==TS_FIN2||s->state==TS_LAST_ACK||s->state==TS_CLOSING||s->state==TS_TIME_WAIT){ s->orphan=1; return; }
    }
    sock_free(s);
}
/* ifconfig-style ioctls */
static int ns_ioctl(struct file *f, uint32_t c, uint32_t a){
    struct nsock *s=S(f);
    if (c==0x5421){ int v=a; if (a>=USER_BASE && uptr_ok((void*)a,4)) v=*(int*)a; if(v) f->flags|=O_NONBLOCK; else f->flags&=~O_NONBLOCK; return 0; }
    if (c==0x8906){ if(!uptr_ok((void*)a,8)) return -EFAULT; ((uint32_t*)a)[0]=unix_now(); ((uint32_t*)a)[1]=(ticks%100)*10000; return 0; }   /* SIOCGSTAMP */
    if (c==0x541B){ int n= s->type==SOCK_STREAM? (int)s->rxn : (s->q?s->q->len:0); if(uptr_ok((void*)a,4)) *(int*)a=n; return 0; }
    if (c==0x890B || c==0x890C){
        if(!uptr_ok((void*)a,56)) return -EFAULT; uint8_t *rt=(uint8_t*)a;
        uint32_t dst=ntohl(*(uint32_t*)(rt+8)), gw=ntohl(*(uint32_t*)(rt+24)), mask=ntohl(*(uint32_t*)(rt+40));
        if (c==0x890B && dst==0 && mask==0 && gw) my_gw=gw;
        return 0;
    }
    if (c>=0x8910 && c<=0x8950){
        if (c==0x8912){ /* SIOCGIFCONF */
            if(!uptr_ok((void*)a,8)) return -EFAULT; int *ifc=(int*)a; uint8_t *o=(uint8_t*)ifc[1]; int cap=ifc[0]; int n=0;
            if (!o||cap<32||!uptr_ok(o,cap)) { ifc[0]=0; return 0; }
            const char *nm[2]={"lo","eth0"}; uint32_t ips[2]={0x7F000001,my_ip};
            for (int i=0;i<2&&(n+32)<=cap;i++){ memset(o+n,0,32); strcpy((char*)o+n,nm[i]); *(uint16_t*)(o+n+16)=2; *(uint32_t*)(o+n+20)=htonl(ips[i]); n+=32; }
            ifc[0]=n; return 0; }
        if(!uptr_ok((void*)a,32)) return -EFAULT;
        if (c==0x8910){ int ix=*(int*)((uint8_t*)a+16); if (ix==1){ memset((void*)a,0,16); strcpy((char*)a,"lo"); return 0; } if (ix==2 && nic_ok){ memset((void*)a,0,16); strcpy((char*)a,"eth0"); return 0; } return -ENODEV; }    /* SIOCGIFNAME */
        uint8_t *r=(uint8_t*)a; int lo=!strcmp((char*)r,"lo"); if (!lo && strcmp((char*)r,"eth0")) return -ENODEV;
        switch (c){
        case 0x8913: *(uint16_t*)(r+16)= lo? (1|8|0x40|0x80) : (1|2|0x40|0x80|0x1000); return 0;
        case 0x8915: memset(r+16,0,16); *(uint16_t*)(r+16)=2; *(uint32_t*)(r+20)=htonl(lo?0x7F000001:my_ip); return 0;
        case 0x8919: memset(r+16,0,16); *(uint16_t*)(r+16)=2; *(uint32_t*)(r+20)=htonl(lo?0:(my_ip|~my_mask)); return 0;
        case 0x891b: memset(r+16,0,16); *(uint16_t*)(r+16)=2; *(uint32_t*)(r+20)=htonl(lo?0xFF000000:my_mask); return 0;
        case 0x8921: *(int*)(r+16)=lo?65536:1500; return 0;
        case 0x8927: memset(r+16,0,16); *(uint16_t*)(r+16)=1; if(!lo) memcpy(r+18,my_mac,6); return 0;
        case 0x8933: *(int*)(r+16)=lo?1:2; return 0;
        case 0x8916: if(!lo) my_ip=ntohl(*(uint32_t*)(r+20)); return 0;
        case 0x891c: if(!lo) my_mask=ntohl(*(uint32_t*)(r+20)); return 0;
        case 0x8946: {                                              /* SIOCETHTOOL: only what libpcap probes */
            uint32_t *e=(uint32_t*)*(uint32_t*)(r+16); if (!e || !uptr_ok(e,8)) return -EFAULT;
            if (e[0]==0x41){                                        /* ETHTOOL_GET_TS_INFO: software timestamps only */
                if (!uptr_ok(e,44)) return -EFAULT; memset(e+1,0,40); e[1]=(1<<3)|(1<<4)|(1<<5); e[2]=0xFFFFFFFFu; return 0; }
            return -95; }                                           /* EOPNOTSUPP */
        case 0x8914: case 0x8917: case 0x8918: case 0x8922: return 0;
        }
    }
    return -ENOTTY;
}
void net_proc_dev(char *o, int n){
    ksnprintf(o,n,"Inter-|   Receive                                                |  Transmit\n face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n    lo:       0       0    0    0    0     0          0         0        0       0    0    0    0     0       0          0\n  eth0: %7u %7u    0    0    0     0          0         0 %7u %7u    0    0    0     0       0          0\n",rx_bytes,rx_packets,tx_bytes,tx_packets);
}
void net_proc_route(char *o, int n){
    ksnprintf(o,n,"Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\neth0\t00000000\t%08X\t0003\t0\t0\t0\t00000000\t0\t0\t0\neth0\t%08X\t00000000\t0001\t0\t0\t0\t%08X\t0\t0\t0\n",htonl(my_gw),htonl(my_ip&my_mask),htonl(my_mask));
}

void net_proc_nex(char *o, int n){
    static const char *st[]={"idle","discover","request","bound","static"};
    ksnprintf(o,n,"nic=%s\ndhcp=%s\nip=%u.%u.%u.%u\nmask=%u.%u.%u.%u\ngw=%u.%u.%u.%u\ndns=%u.%u.%u.%u\nmac=%02x:%02x:%02x:%02x:%02x:%02x\n",
        nic_ok?nic_name:"none",st[dhcp_state>4?4:dhcp_state],
        my_ip>>24,(my_ip>>16)&255,(my_ip>>8)&255,my_ip&255, my_mask>>24,(my_mask>>16)&255,(my_mask>>8)&255,my_mask&255,
        my_gw>>24,(my_gw>>16)&255,(my_gw>>8)&255,my_gw&255, my_dns>>24,(my_dns>>16)&255,(my_dns>>8)&255,my_dns&255,
        my_mac[0],my_mac[1],my_mac[2],my_mac[3],my_mac[4],my_mac[5]);
}

/* mmap() of a packet socket: map the receive ring into the process */
int net_ring_map(struct file *f, uint32_t va, uint32_t len){
    struct nsock *s=S(f);
    if (s->fam!=17 || !s->ring) return -ENODEV;
    if (len>s->ring_len) return -EINVAL;
    for (uint32_t o=0;o<len;o+=PAGE_SIZE) vmm_map(current->pd,va+o,(uint32_t)s->ring+o,PTE_W|PTE_U|PTE_NOFREE);
    return 0;
}
