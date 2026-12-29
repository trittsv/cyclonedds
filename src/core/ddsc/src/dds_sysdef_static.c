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

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/string.h"
#include "dds__qos.h"
#include "dds__sysdef_model.h"
#include "dds__sysdef_parser.h"
#include "dds__sysdef_static.h"

static void merge_entity_qos (dds_qos_t *dst, const struct dds_sysdef_qos *qos, enum dds_sysdef_qos_kind kind, uint64_t mask)
{
  dds_qos_t *tmp = dds_create_qos ();
  for (const struct dds_sysdef_qos *q = qos; q != NULL; q = (const struct dds_sysdef_qos *) q->xmlnode.next)
  {
    if (q->kind != kind)
      continue;
    dds_merge_qos (tmp, q->qos);
    (void) dds_sysdef_merge_profile_qos (q, q->base_profile, &tmp);
  }
  ddsi_xqos_mergein_missing (dst, tmp, mask);
  dds_delete_qos (tmp);
}

static dds_return_t add_endpoint (struct ddsi_static_participant *spp, const char *pubsub_name, bool is_writer, const char *name, const struct dds_sysdef_topic *topic, const struct dds_sysdef_qos *qos, const struct dds_sysdef_qos *pubsub_qos)
{
  const char *kindstr = is_writer ? "writer" : "reader";
  (void) kindstr;
  if (pubsub_name == NULL || name == NULL)
  {
    SYSDEF_ERROR ("%s: %s or its parent has no name\n", spp->name, kindstr);
    return DDS_RETCODE_BAD_PARAMETER;
  }
  if (topic == NULL || topic->name == NULL || topic->register_type_ref == NULL || topic->register_type_ref->type_ref == NULL)
  {
    SYSDEF_ERROR ("%s::%s::%s: %s has no topic or no type\n", spp->name, pubsub_name, name, kindstr);
    return DDS_RETCODE_BAD_PARAMETER;
  }

  char *full_name;
  (void) ddsrt_asprintf (&full_name, "%s" SD_REF_SEPARATOR "%s", pubsub_name, name);
  for (uint32_t i = 0; i < spp->n_endpoints; i++)
  {
    if (spp->endpoints[i].is_writer == is_writer && strcmp (spp->endpoints[i].name, full_name) == 0)
    {
      SYSDEF_ERROR ("%s::%s: duplicate %s\n", spp->name, full_name, kindstr);
      ddsrt_free (full_name);
      return DDS_RETCODE_BAD_PARAMETER;
    }
  }

  spp->endpoints = ddsrt_realloc (spp->endpoints, (spp->n_endpoints + 1) * sizeof (*spp->endpoints));
  struct ddsi_static_endpoint * const sep = &spp->endpoints[spp->n_endpoints++];
  sep->name = full_name;
  sep->is_writer = is_writer;
  sep->topic_name = ddsrt_strdup (topic->name);
  /* Cyclone always uses the name of the type itself, regardless of the name used for registering it */
  sep->type_name = ddsrt_strdup (topic->register_type_ref->type_ref->name);
  sep->qos = dds_create_qos ();

  /* Same order of precedence as when creating a reader/writer: own, publisher/subscriber, topic */
  const uint64_t mask = (is_writer ? DDS_WRITER_QOS_MASK : DDS_READER_QOS_MASK) & ~DDSI_QP_ENTITY_NAME;
  merge_entity_qos (sep->qos, qos, is_writer ? DDS_SYSDEF_WRITER_QOS : DDS_SYSDEF_READER_QOS, mask);
  merge_entity_qos (sep->qos, pubsub_qos, is_writer ? DDS_SYSDEF_PUBLISHER_QOS : DDS_SYSDEF_SUBSCRIBER_QOS, DDSI_QP_PARTITION | DDSI_QP_PRESENTATION | DDSI_QP_GROUP_DATA);
  merge_entity_qos (sep->qos, topic->qos, DDS_SYSDEF_TOPIC_QOS, mask | DDSI_QP_TOPIC_DATA);
  return DDS_RETCODE_OK;
}

static dds_return_t add_endpoints (struct ddsi_static_participant *spp, const struct dds_sysdef_participant *pp)
{
  dds_return_t ret;
  /* Endpoints of the participants it is based on come first */
  if (pp->base != NULL && (ret = add_endpoints (spp, pp->base)) != DDS_RETCODE_OK)
    return ret;
  for (const struct dds_sysdef_publisher *pub = pp->publishers; pub != NULL; pub = (const struct dds_sysdef_publisher *) pub->xmlnode.next)
    for (const struct dds_sysdef_writer *wr = pub->writers; wr != NULL; wr = (const struct dds_sysdef_writer *) wr->xmlnode.next)
      if ((ret = add_endpoint (spp, pub->name, true, wr->name, wr->topic, wr->qos, pub->qos)) != DDS_RETCODE_OK)
        return ret;
  for (const struct dds_sysdef_subscriber *sub = pp->subscribers; sub != NULL; sub = (const struct dds_sysdef_subscriber *) sub->xmlnode.next)
    for (const struct dds_sysdef_reader *rd = sub->readers; rd != NULL; rd = (const struct dds_sysdef_reader *) rd->xmlnode.next)
      if ((ret = add_endpoint (spp, sub->name, false, rd->name, rd->topic, rd->qos, sub->qos)) != DDS_RETCODE_OK)
        return ret;
  return DDS_RETCODE_OK;
}

static dds_return_t add_participant (struct ddsi_static_system *sys, const char *applib_name, const char *app_name, const struct dds_sysdef_participant *pp, uint32_t domain_id)
{
  const struct dds_sysdef_domain *domain = NULL;
  for (const struct dds_sysdef_participant *p = pp; p != NULL; p = p->base)
  {
    if (p->domain_ref == NULL)
      continue;
    if (domain == NULL)
      domain = p->domain_ref;
    else if (domain != p->domain_ref)
    {
      SYSDEF_ERROR ("%s::%s::%s: domain is different from that of the participant it is based on\n", applib_name, app_name, pp->name ? pp->name : "");
      return DDS_RETCODE_BAD_PARAMETER;
    }
  }
  if (applib_name == NULL || app_name == NULL || pp->name == NULL)
  {
    SYSDEF_ERROR ("participant, application or application library has no name\n");
    return DDS_RETCODE_BAD_PARAMETER;
  }
  if (domain == NULL)
  {
    SYSDEF_ERROR ("%s::%s::%s: participant has no domain\n", applib_name, app_name, pp->name);
    return DDS_RETCODE_BAD_PARAMETER;
  }
  if (domain->domain_id != domain_id)
    return DDS_RETCODE_OK;

  char *name;
  (void) ddsrt_asprintf (&name, "%s" SD_REF_SEPARATOR "%s" SD_REF_SEPARATOR "%s", applib_name, app_name, pp->name);
  for (uint32_t i = 0; i < sys->n_participants; i++)
  {
    if (strcmp (sys->participants[i].name, name) == 0)
    {
      SYSDEF_ERROR ("%s: duplicate participant\n", name);
      ddsrt_free (name);
      return DDS_RETCODE_BAD_PARAMETER;
    }
  }

  sys->participants = ddsrt_realloc (sys->participants, (sys->n_participants + 1) * sizeof (*sys->participants));
  struct ddsi_static_participant * const spp = &sys->participants[sys->n_participants++];
  spp->name = name;
  spp->qos = dds_create_qos ();
  spp->n_endpoints = 0;
  spp->endpoints = NULL;
  for (const struct dds_sysdef_participant *p = pp; p != NULL; p = p->base)
    merge_entity_qos (spp->qos, p->qos, DDS_SYSDEF_PARTICIPANT_QOS, DDS_PARTICIPANT_QOS_MASK & ~DDSI_QP_ENTITY_NAME);
  return add_endpoints (spp, pp);
}

dds_return_t dds_sysdef_get_static_system (const struct dds_sysdef_system *sysdef, uint32_t domain_id, struct ddsi_static_system **sys)
{
  struct ddsi_static_system *s = ddsrt_calloc (1, sizeof (*s));
  dds_return_t ret;
  for (const struct dds_sysdef_application_lib *lib = sysdef->application_libs; lib != NULL; lib = (const struct dds_sysdef_application_lib *) lib->xmlnode.next)
  {
    for (const struct dds_sysdef_application *app = lib->applications; app != NULL; app = (const struct dds_sysdef_application *) app->xmlnode.next)
    {
      for (const struct dds_sysdef_participant *pp = app->participants; pp != NULL; pp = (const struct dds_sysdef_participant *) pp->xmlnode.next)
      {
        if ((ret = add_participant (s, lib->name, app->name, pp, domain_id)) != DDS_RETCODE_OK)
        {
          ddsi_static_system_free (s);
          return ret;
        }
      }
    }
  }
  *sys = s;
  return DDS_RETCODE_OK;
}
