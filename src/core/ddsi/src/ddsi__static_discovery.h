// Copyright(c) 2026 ZettaScale Technology and others
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDSI__STATIC_DISCOVERY_H
#define DDSI__STATIC_DISCOVERY_H

#include "dds/ddsrt/time.h"
#include "dds/ddsi/ddsi_static_discovery.h"
#include "dds/ddsi/ddsi_plist.h"

#if defined (__cplusplus)
extern "C" {
#endif

struct ddsi_participant;
struct ddsi_proxy_participant;
struct ddsi_proxy_endpoint_common;
struct ddsi_receiver_state;
struct ddsi_reader;
struct ddsi_writer;

/* Static discovery replaces SEDP between participants that are both described in the same
   system definition.  SPDP remains in use, with one additional parameter that contains:
   - the digest of the system definition
   - the index of the participant in the definition
   - for each endpoint of the participant, whether it currently exists and those properties of
     it that are not in the definition because they follow from the type

   The latter is a 32-bit number that is 0 if the endpoint doesn't exist, else the most
   significant 24 bits are those of the entity id and the others are flags.  Using a regular
   entity id for each incarnation of the endpoint means deleting and creating it again looks
   the same as it does with SEDP.

   A local participant that isn't statically defined does exchange SEDP data with a remote one
   that is. The proxy endpoints are shared by all local participants, but the ones created from
   the system definition have no type information. Matching those with endpoints of dynamic
   participants is therefore postponed until the SEDP data arrives. Between statically defined
   ones the type information is never used, else the outcome would depend on the presence of
   other participants and on timing. */
#define DDSI_STATIC_EPSTATE_KEYED             0x01u /* topic has a key */
#define DDSI_STATIC_EPSTATE_XCDR1             0x02u /* writer uses/reader accepts XCDR1 */
#define DDSI_STATIC_EPSTATE_XCDR2             0x04u /* writer uses/reader accepts XCDR2 */
#define DDSI_STATIC_EPSTATE_REQUESTS_KEYHASH  0x08u /* reader wants key hashes */

struct ddsi_static_pp_state;
struct ddsi_static_proxypp_state;

/** @brief Allocate state for a new local participant, null pointer if it is not statically defined
 * @component static_discovery */
struct ddsi_static_pp_state *ddsi_static_pp_state_new (const struct ddsi_domaingv *gv, const dds_qos_t *qos)
  ddsrt_nonnull_all;

/** @brief Free state of a local participant
 * @component static_discovery */
void ddsi_static_pp_state_free (struct ddsi_static_pp_state *st);

/** @brief Add the static discovery information to the SPDP data; pp->e.lock must be held if other threads can access pp
 * @component static_discovery */
void ddsi_static_add_to_spdp (const struct ddsi_participant *pp, ddsi_plist_t *dst)
  ddsrt_nonnull_all;

/** @brief Announce the existence of a writer, no-op if the participant is not statically defined
 * @component static_discovery */
void ddsi_static_announce_writer (struct ddsi_writer *wr)
  ddsrt_nonnull_all;

/** @brief Announce the existence of a reader, no-op if the participant is not statically defined
 * @component static_discovery */
void ddsi_static_announce_reader (struct ddsi_reader *rd)
  ddsrt_nonnull_all;

/** @brief Announce an endpoint is gone and make it available again, no-op if it isn't a static one
 * @component static_discovery */
void ddsi_static_retract_endpoint (struct ddsi_participant *pp, const ddsi_guid_t *guid)
  ddsrt_nonnull_all;

/** @brief Allocate state for a new proxy participant, null pointer if it is to be treated as a regular one
 * @component static_discovery */
DDS_EXPORT_INTERNAL_FUNCTION struct ddsi_static_proxypp_state *ddsi_static_proxypp_state_new (const struct ddsi_domaingv *gv, const ddsi_guid_t *ppguid, const ddsi_plist_t *datap)
  ddsrt_nonnull_all;

/** @brief Free state of a proxy participant
 * @component static_discovery */
DDS_EXPORT_INTERNAL_FUNCTION void ddsi_static_proxypp_state_free (struct ddsi_static_proxypp_state *st);

/** @brief Create/delete proxy endpoints based on received SPDP data, no-op if it is a regular proxy participant
 * @component static_discovery */
void ddsi_static_update_proxy_endpoints (const struct ddsi_receiver_state *rst, struct ddsi_proxy_participant *proxypp, const ddsi_plist_t *datap, ddsrt_wctime_t timestamp)
  ddsrt_nonnull_all;

/** @brief Whether the SEDP endpoints of these participants must not be matched
 * @component static_discovery */
bool ddsi_static_suppress_sedp (const struct ddsi_participant *pp, const struct ddsi_proxy_participant *proxypp, ddsi_entityid_t entityid)
  ddsrt_nonnull_all;

/** @brief Whether matching must be postponed until SEDP data has been received for the proxy endpoint
 * @component static_discovery */
bool ddsi_static_await_sedp (const struct ddsi_participant *pp, const struct ddsi_proxy_endpoint_common *c)
  ddsrt_nonnull_all;

/** @brief Whether the type information of the proxy endpoint must be ignored in matching
 * @component static_discovery */
bool ddsi_static_ignore_type (const struct ddsi_participant *pp, const struct ddsi_proxy_participant *proxypp)
  ddsrt_nonnull_all;

/** @brief Check the size of the SPDP message, which can't be fragmented, against the configured maximum
 * @component static_discovery */
dds_return_t ddsi_static_check_spdp_size (const struct ddsi_participant *pp)
  ddsrt_nonnull_all;

#if defined (__cplusplus)
}
#endif

#endif /* DDSI__STATIC_DISCOVERY_H */
