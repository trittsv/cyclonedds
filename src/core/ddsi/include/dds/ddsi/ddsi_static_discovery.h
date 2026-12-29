// Copyright(c) 2026 ZettaScale Technology and others
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDSI_STATIC_DISCOVERY_H
#define DDSI_STATIC_DISCOVERY_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/export.h"
#include "dds/ddsrt/retcode.h"
#include "dds/ddsi/ddsi_guid.h"
#include "dds/ddsi/ddsi_xqos.h"

#if defined (__cplusplus)
extern "C" {
#endif

struct ddsi_domaingv;
struct ddsi_participant;

/** Upper limit to the number of endpoints of a statically defined participant: the state of
    all these is part of a single SPDP message and those can't be fragmented */
#define DDSI_STATIC_MAX_ENDPOINTS 2048u

/** @brief Statically defined reader or writer */
struct ddsi_static_endpoint {
  char *name;       /**< publisher/subscriber name + "::" + reader/writer name, unique in participant for a kind */
  bool is_writer;
  char *topic_name;
  char *type_name;
  dds_qos_t *qos;   /**< QoS as defined, without the defaults */
};

/** @brief Statically defined participant */
struct ddsi_static_participant {
  char *name;       /**< matches with the entity name QoS of a participant */
  dds_qos_t *qos;   /**< QoS as defined, without the defaults */
  uint32_t n_endpoints;
  struct ddsi_static_endpoint *endpoints;
};

/** @brief All statically defined participants in a domain
 *
 * All peers must have exactly the same definition, including the order of the participants
 * and endpoints, as they are referred to by index in the discovery data.  The digest is
 * used for checking this. */
struct ddsi_static_system {
  uint32_t digest[4]; /**< computed by @ref ddsi_set_static_system */
  uint32_t n_participants;
  struct ddsi_static_participant *participants;
};

/**
 * @brief Free a static system definition and everything it contains
 * @component static_discovery
 *
 * @param[in] sys  definition to free, may be a null pointer
 */
DDS_EXPORT void ddsi_static_system_free (struct ddsi_static_system *sys);

/**
 * @brief Enable static discovery in a domain
 * @component static_discovery
 *
 * To be called in between @ref ddsi_init and @ref ddsi_start.
 *
 * @param[in,out] gv   domain globals
 * @param[in] sys      system definition, ownership is transferred if successful
 *
 * @returns DDS_RETCODE_OK or an error
 * @retval DDS_RETCODE_UNSUPPORTED the configuration contains settings that can't be combined
 *         with static discovery
 * @retval DDS_RETCODE_BAD_PARAMETER invalid system definition
 */
DDS_EXPORT dds_return_t ddsi_set_static_system (struct ddsi_domaingv *gv, struct ddsi_static_system *sys);

/**
 * @brief Look up the definition of a participant
 * @component static_discovery
 *
 * @param[in] gv   domain globals
 * @param[in] qos  participant QoS, the entity name is what matters
 *
 * @returns the definition or a null pointer if there is none
 */
DDS_EXPORT const struct ddsi_static_participant *ddsi_lookup_static_participant (const struct ddsi_domaingv *gv, const dds_qos_t *qos);

/**
 * @brief Reserve a static endpoint for a reader/writer that is about to be created
 * @component static_discovery
 *
 * @param[in] pp   participant, must be statically defined
 * @param[in] ep   endpoint definition, must be one of those of the participant
 *
 * @returns DDS_RETCODE_OK or an error
 * @retval DDS_RETCODE_PRECONDITION_NOT_MET the endpoint exists already
 */
DDS_EXPORT dds_return_t ddsi_claim_static_endpoint (struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep);

/**
 * @brief Undo @ref ddsi_claim_static_endpoint if creating the reader/writer failed
 * @component static_discovery
 *
 * @param[in] pp   participant, must be statically defined
 * @param[in] ep   endpoint definition, must have been claimed
 */
DDS_EXPORT void ddsi_unclaim_static_endpoint (struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep);

/**
 * @brief Set the entity id for a claimed static endpoint
 * @component static_discovery
 *
 * Must be done before creating the reader/writer in DDSI.  Deleting the reader/writer
 * makes the static endpoint available again.
 *
 * @param[in] pp   participant, must be statically defined
 * @param[in] ep   endpoint definition, must have been claimed
 * @param[in] entityid  entity id of the reader/writer
 */
DDS_EXPORT void ddsi_bind_static_endpoint (struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep, ddsi_entityid_t entityid);

#if defined (__cplusplus)
}
#endif

#endif /* DDSI_STATIC_DISCOVERY_H */
