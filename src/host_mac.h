#ifndef HOST_MAC_H
#define HOST_MAC_H

/* Locally-administered unicast MAC used for every frame we originate
 * ourselves (the DHCP client and the utun bridge share one MAC -- the
 * device only ever sees one peer on this point-to-point USB link, so
 * there's no ambiguity in reusing it). The EEM spec's Appendix C leaves
 * the host-side MAC entirely up to us. */
#define HOST_MAC_BYTES {0x02, 0x00, 0x00, 0xAA, 0xBB, 0xCC}

#endif
