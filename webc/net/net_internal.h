/* net_internal.h — NET_INTERNAL marks the functions the net/ sources share
 * with each other but not with apps.
 *
 * In the multi-file build it is empty, so they are ordinary extern functions
 * and the tests can reach the protocol code. webc.h defines it as static
 * first (net/webc_preamble.h): a later definition without a storage class
 * takes the internal linkage of that declaration, so the generated header
 * exports only the API in net.h.
 */

#ifndef NET_INTERNAL_H
#define NET_INTERNAL_H

#ifndef NET_INTERNAL
#define NET_INTERNAL
#endif

#endif
