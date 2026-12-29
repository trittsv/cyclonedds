// Copyright(c) 2026 ZettaScale Technology and others
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__STATIC_DISCOVERY_H
#define DDS__STATIC_DISCOVERY_H

#include "dds/ddsi/ddsi_static_discovery.h"
#include "dds__types.h"

#if defined (__cplusplus)
extern "C" {
#endif

/**
 * @brief Load the system definition if one is configured
 * @component static_discovery
 *
 * @param[in] domain  domain with DDSI initialized but not yet started
 *
 * @return a DDS return code
 */
dds_return_t dds_static_discovery_init (struct dds_domain *domain);

/**
 * @brief Look up the definition of a participant that is about to be created and complete its QoS
 * @component static_discovery
 *
 * @param[in] gv       domain globals
 * @param[in,out] qos  participant QoS as set by the application, without the defaults
 * @param[out] spp     the definition, or a null pointer if it isn't statically defined
 *
 * @return a DDS return code
 */
dds_return_t dds_static_participant_init (const struct ddsi_domaingv *gv, dds_qos_t *qos, const struct ddsi_static_participant **spp);

/**
 * @brief Look up the definition of a reader/writer that is about to be created and complete its QoS
 * @component static_discovery
 *
 * It is an error for a reader/writer in a statically defined participant not to be in the
 * system definition, or to have a type or QoS that contradicts it: other nodes rely on it.
 *
 * @param[in] pubsub   publisher or subscriber
 * @param[in] tp       topic
 * @param[in,out] qos  reader/writer QoS as set by the application, without anything inherited and without the defaults
 * @param[out] sep     the definition, or a null pointer if the participant isn't statically defined
 *
 * @return a DDS return code
 */
dds_return_t dds_static_endpoint_init (const struct dds_entity *pubsub, const struct dds_topic *tp, dds_qos_t *qos, const struct ddsi_static_endpoint **sep);

/**
 * @brief Whether changing the QoS is disallowed because the entity is part of a system definition
 * @component static_discovery
 *
 * @param[in] e        entity
 *
 * @return true iff changing the QoS is not allowed
 */
bool dds_static_qos_is_immutable (const struct dds_entity *e);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__STATIC_DISCOVERY_H */
