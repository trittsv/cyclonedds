// Copyright(c) 2026 ZettaScale Technology and others
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <assert.h>
#include <string.h>

#include "dds/features.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsi/ddsi_domaingv.h"
#include "dds/ddsi/ddsi_log.h"
#include "dds/ddsi/ddsi_sertype.h"
#include "dds__entity.h"
#include "dds__qos.h"
#include "dds__static_discovery.h"
#ifdef DDS_HAS_QOS_PROVIDER
#include "dds__sysdef_parser.h"
#include "dds__sysdef_static.h"
#include "dds__sysdef_validation.h"
#endif

/* Settings that peers can observe in one way or another, and that therefore must be what the
   peers believe it to be based on the system definition.  Data representation is missing because
   it generally follows from the type and is included in the discovery data. */
#define PEER_VISIBLE_QOS_MASK \
  (DDSI_QP_USER_DATA | DDSI_QP_TOPIC_DATA | DDSI_QP_GROUP_DATA | DDSI_QP_DURABILITY | DDSI_QP_DEADLINE | \
   DDSI_QP_LATENCY_BUDGET | DDSI_QP_LIVELINESS | DDSI_QP_RELIABILITY | DDSI_QP_DESTINATION_ORDER | \
   DDSI_QP_LIFESPAN | DDSI_QP_OWNERSHIP | DDSI_QP_OWNERSHIP_STRENGTH | DDSI_QP_PRESENTATION | \
   DDSI_QP_PARTITION | DDSI_QP_TIME_BASED_FILTER | DDSI_QP_TRANSPORT_PRIORITY | \
   DDSI_QP_ADLINK_WRITER_DATA_LIFECYCLE | DDSI_QP_TYPE_CONSISTENCY_ENFORCEMENT)

dds_return_t dds_static_discovery_init (struct dds_domain *domain)
{
  struct ddsi_domaingv * const gv = &domain->gv;
  const char *uri = gv->config.system_definition;
  if (uri == NULL || *uri == 0)
    return DDS_RETCODE_OK;

#ifdef DDS_HAS_QOS_PROVIDER
  const char *source = (uri[0] == '<') ? "in configuration" : uri;
  struct dds_sysdef_system *sysdef;
  struct ddsi_static_system *sys = NULL;
  dds_return_t ret;
  if (domain->psmx_instances.length > 0)
  {
    GVERROR ("static discovery: PSMX is not supported\n");
    return DDS_RETCODE_UNSUPPORTED;
  }
  if ((ret = dds_sysdef_read (uri, &sysdef, SYSDEF_SCOPE_ALL_LIB)) != DDS_RETCODE_OK)
  {
    GVERROR ("static discovery: failed to read system definition %s\n", source);
    return ret;
  }
  if ((ret = dds_validate_qos_lib (sysdef, ~(uint64_t)0)) == DDS_RETCODE_OK)
    ret = dds_sysdef_get_static_system (sysdef, gv->config.extDomainId.value, &sys);
  dds_sysdef_fini_sysdef (sysdef);
  if (ret != DDS_RETCODE_OK)
  {
    GVERROR ("static discovery: invalid system definition %s\n", source);
    return ret;
  }
  if ((ret = ddsi_set_static_system (gv, sys)) != DDS_RETCODE_OK)
    ddsi_static_system_free (sys);
  return ret;
#else
  GVERROR ("static discovery: Discovery/SystemDefinition is set, but support for system definitions is not included in this build\n");
  return DDS_RETCODE_UNSUPPORTED;
#endif
}

static bool has_security_properties (const dds_qos_t *qos)
{
  if (qos->present & DDSI_QP_PROPERTY_LIST)
    for (uint32_t i = 0; i < qos->property.value.n; i++)
      if (strncmp (qos->property.value.props[i].name, "dds.sec.", 8) == 0)
        return true;
  return false;
}

dds_return_t dds_static_participant_init (const struct ddsi_domaingv *gv, dds_qos_t *qos, const struct ddsi_static_participant **spp)
{
  if ((*spp = ddsi_lookup_static_participant (gv, qos)) == NULL)
    return DDS_RETCODE_OK;
  if (has_security_properties (qos))
  {
    GVERROR ("static discovery: %s: DDS Security is not supported\n", (*spp)->name);
    return DDS_RETCODE_UNSUPPORTED;
  }
  ddsi_xqos_mergein_missing (qos, (*spp)->qos, ~(uint64_t)0);
  return DDS_RETCODE_OK;
}

static const char *get_entity_name (const dds_qos_t *qos)
{
  return (qos != NULL && (qos->present & DDSI_QP_ENTITY_NAME)) ? qos->entity_name : NULL;
}

static bool match_name (const char *full_name, const char *pubsub_name, const char *name)
{
  /* full_name is "publisher/subscriber::reader/writer", null pointer matches anything; the
     name of the reader/writer is allowed to be either the full name or the last part */
  const char *sep = strstr (full_name, "::");
  assert (sep != NULL);
  if (pubsub_name != NULL && !(strlen (pubsub_name) == (size_t) (sep - full_name) && strncmp (pubsub_name, full_name, (size_t) (sep - full_name)) == 0))
    return false;
  return name == NULL || strcmp (name, full_name) == 0 || strcmp (name, sep + 2) == 0;
}

static uint32_t find_endpoints (const struct ddsi_static_participant *spp, bool is_writer, const char *pubsub_name, const char *name, const char *topic_name, const struct ddsi_static_endpoint **sep)
{
  uint32_t n = 0;
  for (uint32_t i = 0; i < spp->n_endpoints; i++)
  {
    const struct ddsi_static_endpoint * const ep = &spp->endpoints[i];
    if (ep->is_writer == is_writer && strcmp (ep->topic_name, topic_name) == 0 && match_name (ep->name, pubsub_name, name))
    {
      *sep = ep;
      n++;
    }
  }
  return n;
}

static dds_return_t merge_and_check_qos (const struct ddsi_domaingv *gv, const struct ddsi_static_participant *spp, const struct ddsi_static_endpoint *sep, dds_qos_t *qos, const dds_qos_t *pubsub_qos, const dds_qos_t *topic_qos)
{
  const dds_qos_t *defqos = sep->is_writer ? &ddsi_default_qos_writer : &ddsi_default_qos_reader;
  const uint64_t epmask = sep->is_writer ? DDS_WRITER_QOS_MASK : DDS_READER_QOS_MASK;

  /* The QoS of a publisher/subscriber always includes the defaults, so there is no way of knowing
     whether the application chose these settings: assume it only did so for the others */
  if (pubsub_qos)
    ddsi_xqos_mergein_missing (qos, pubsub_qos, ddsi_xqos_delta (pubsub_qos, &ddsi_default_qos_publisher_subscriber, ~DDSI_QP_ENTITY_NAME));
  if (topic_qos)
    ddsi_xqos_mergein_missing (qos, topic_qos, (epmask | DDSI_QP_TOPIC_DATA) & ~DDSI_QP_ENTITY_NAME);

  dds_qos_t *expected = dds_create_qos ();
  ddsi_xqos_mergein_missing (expected, sep->qos, ~(uint64_t)0);
  ddsi_xqos_mergein_missing (expected, defqos, ~(uint64_t)0);
  const uint64_t delta = ddsi_xqos_delta (qos, expected, qos->present & (sep->qos->present | PEER_VISIBLE_QOS_MASK));
  dds_delete_qos (expected);
  if (delta != 0)
  {
    GVERROR ("static discovery: %s::%s: QoS set by the application contradicts the system definition (policies %"PRIx64")\n", spp->name, sep->name, delta);
    return DDS_RETCODE_INCONSISTENT_POLICY;
  }

  ddsi_xqos_mergein_missing (qos, sep->qos, ~(uint64_t)0);
  if (!(qos->present & DDSI_QP_ENTITY_NAME))
    dds_qset_entity_name (qos, sep->name);
  return DDS_RETCODE_OK;
}

dds_return_t dds_static_endpoint_init (const struct dds_entity *pubsub, const struct dds_topic *tp, dds_qos_t *qos, const struct ddsi_static_endpoint **sep)
{
  const struct ddsi_domaingv * const gv = &pubsub->m_domain->gv;
  const struct ddsi_static_participant * const spp = dds_entity_participant (pubsub)->m_static;
  *sep = NULL;
  if (spp == NULL)
    return DDS_RETCODE_OK;

  const bool is_writer = (dds_entity_kind (pubsub) == DDS_KIND_PUBLISHER);
  const char *name = get_entity_name (qos);
  const char *kindstr = is_writer ? "writer" : "reader";
  uint32_t n = find_endpoints (spp, is_writer, NULL, name, tp->m_name, sep);
  if (n > 1 && get_entity_name (pubsub->m_qos) != NULL)
    n = find_endpoints (spp, is_writer, get_entity_name (pubsub->m_qos), name, tp->m_name, sep);
  if (n != 1)
  {
    GVERROR ("static discovery: %s: %s %s for topic %s %s\n", spp->name, kindstr, name ? name : "(unnamed)", tp->m_name,
             (n == 0) ? "is not in the system definition" : "is ambiguous, set the entity name of it and/or its parent");
    *sep = NULL;
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  }
  if (strcmp ((*sep)->type_name, tp->m_stype->type_name) != 0)
  {
    GVERROR ("static discovery: %s::%s: type is %s but it is %s in the system definition\n", spp->name, (*sep)->name, tp->m_stype->type_name, (*sep)->type_name);
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  }
  return merge_and_check_qos (gv, spp, *sep, qos, pubsub->m_qos, tp->m_ktopic->qos);
}

bool dds_static_qos_is_immutable (const struct dds_entity *e)
{
  switch (dds_entity_kind (e))
  {
    case DDS_KIND_TOPIC:
    case DDS_KIND_PUBLISHER:
    case DDS_KIND_SUBSCRIBER:
    case DDS_KIND_WRITER:
    case DDS_KIND_READER:
      return dds_entity_participant (e)->m_static != NULL;
    default:
      return false;
  }
}
