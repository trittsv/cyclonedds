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

#include "dds/ddsrt/bswap.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/md5.h"
#include "dds/ddsrt/string.h"
#include "dds/ddsrt/sync.h"
#include "dds/ddsi/ddsi_domaingv.h"
#include "dds/ddsi/ddsi_endpoint.h"
#include "dds/ddsi/ddsi_log.h"
#include "dds/ddsi/ddsi_proxy_endpoint.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "ddsi__discovery_endpoint.h"
#include "ddsi__discovery_spdp.h"
#include "ddsi__endpoint.h"
#include "ddsi__entity.h"
#include "ddsi__misc.h"
#include "ddsi__participant.h"
#include "ddsi__plist.h"
#include "ddsi__protocol.h"
#include "ddsi__proxy_participant.h"
#include "ddsi__radmin.h"
#include "ddsi__static_discovery.h"
#include "ddsi__tran.h"
#include "ddsi__xmsg.h"
#include "ddsi__xqos.h"

/* Included in the digest, change when changing the interpretation of the discovery data */
#define DIGEST_VERSION "cyclonedds static discovery 1"

struct local_endpoint_state {
  bool claimed;
  ddsi_entityid_t entityid; /* 0 if not known yet */
};

struct ddsi_static_pp_state {
  const struct ddsi_static_participant *def; /* aliases gv->static_system */
  struct local_endpoint_state *eps; /* [pp->e.lock] */
  uint32_t *announced; /* DDSI_STATIC_EPSTATE_..., [pp->e.lock] */
};

struct ddsi_static_proxypp_state {
  const struct ddsi_static_participant *def; /* aliases gv->static_system */
  uint32_t *known; /* DDSI_STATIC_EPSTATE_..., only accessed when handling SPDP messages */
};

/************** SYSTEM DEFINITION **************/

void ddsi_static_system_free (struct ddsi_static_system *sys)
{
  if (sys == NULL)
    return;
  for (uint32_t i = 0; i < sys->n_participants; i++)
  {
    struct ddsi_static_participant * const pp = &sys->participants[i];
    for (uint32_t j = 0; j < pp->n_endpoints; j++)
    {
      struct ddsi_static_endpoint * const ep = &pp->endpoints[j];
      ddsrt_free (ep->name);
      ddsrt_free (ep->topic_name);
      ddsrt_free (ep->type_name);
      if (ep->qos)
      {
        ddsi_xqos_fini (ep->qos);
        ddsrt_free (ep->qos);
      }
    }
    ddsrt_free (pp->endpoints);
    ddsrt_free (pp->name);
    if (pp->qos)
    {
      ddsi_xqos_fini (pp->qos);
      ddsrt_free (pp->qos);
    }
  }
  ddsrt_free (sys->participants);
  ddsrt_free (sys);
}

static void digest_u32 (ddsrt_md5_state_t *st, uint32_t x)
{
  const uint32_t x_be = ddsrt_toBE4u (x);
  ddsrt_md5_append (st, (const ddsrt_md5_byte_t *) &x_be, sizeof (x_be));
}

static void digest_string (ddsrt_md5_state_t *st, const char *str)
{
  const uint32_t len = (uint32_t) strlen (str);
  digest_u32 (st, len);
  ddsrt_md5_append (st, (const ddsrt_md5_byte_t *) str, len);
}

static void digest_qos (struct ddsi_domaingv *gv, ddsrt_md5_state_t *st, const dds_qos_t *qos, const dds_qos_t *defqos, enum ddsi_plist_context_kind context_kind)
{
  /* Including the defaults means different defaults result in a different digest */
  ddsi_plist_t ps;
  ddsi_plist_init_empty (&ps);
  ddsi_xqos_mergein_missing (&ps.qos, qos, ~(uint64_t)0);
  ddsi_xqos_mergein_missing (&ps.qos, defqos, ~(uint64_t)0);
  struct ddsi_xmsg *msg = ddsi_xmsg_new (gv->xmsgpool, &ddsi_nullguid, NULL, 0, DDSI_XMSG_KIND_DATA);
  ddsi_plist_addtomsg_bo (msg, &ps, 0, ~(uint64_t)0, DDSRT_BOSEL_BE, context_kind);
  size_t sz;
  const void *payload = ddsi_xmsg_payload (&sz, msg);
  digest_u32 (st, (uint32_t) sz);
  ddsrt_md5_append (st, (const ddsrt_md5_byte_t *) payload, (uint32_t) sz);
  ddsi_xmsg_free (msg);
  ddsi_plist_fini (&ps);
}

static void set_digest (struct ddsi_domaingv *gv, struct ddsi_static_system *sys)
{
  ddsrt_md5_state_t st;
  ddsrt_md5_init (&st);
  digest_string (&st, DIGEST_VERSION);
  digest_u32 (&st, sys->n_participants);
  for (uint32_t i = 0; i < sys->n_participants; i++)
  {
    const struct ddsi_static_participant * const pp = &sys->participants[i];
    digest_string (&st, pp->name);
    digest_qos (gv, &st, pp->qos, &ddsi_default_qos_participant, DDSI_PLIST_CONTEXT_PARTICIPANT);
    digest_u32 (&st, pp->n_endpoints);
    for (uint32_t j = 0; j < pp->n_endpoints; j++)
    {
      const struct ddsi_static_endpoint * const ep = &pp->endpoints[j];
      digest_string (&st, ep->name);
      digest_u32 (&st, ep->is_writer);
      digest_string (&st, ep->topic_name);
      digest_string (&st, ep->type_name);
      digest_qos (gv, &st, ep->qos, ep->is_writer ? &ddsi_default_qos_writer : &ddsi_default_qos_reader, DDSI_PLIST_CONTEXT_ENDPOINT);
    }
  }
  union { ddsrt_md5_byte_t bytes[16]; uint32_t u[4]; } digest;
  ddsrt_md5_finish (&st, digest.bytes);
  for (int i = 0; i < 4; i++)
    sys->digest[i] = ddsrt_fromBE4u (digest.u[i]);
}

static dds_return_t check_static_endpoint (struct ddsi_domaingv *gv, const struct ddsi_static_participant *pp, const struct ddsi_static_endpoint *ep)
{
  dds_return_t ret;
  dds_qos_t qos;
  ddsi_xqos_init_empty (&qos);
  ddsi_xqos_mergein_missing (&qos, ep->qos, ~(uint64_t)0);
  ddsi_xqos_mergein_missing (&qos, ep->is_writer ? &ddsi_default_qos_writer : &ddsi_default_qos_reader, ~(uint64_t)0);
  if ((ret = ddsi_xqos_valid (&gv->logconfig, &qos)) != DDS_RETCODE_OK)
    GVERROR ("static discovery: %s::%s: invalid QoS\n", pp->name, ep->name);
  else if (!ep->is_writer && qos.type_consistency.force_type_validation)
  {
    /* there is no type information for remote endpoints, so this would never match */
    GVERROR ("static discovery: %s::%s: force type validation is not supported\n", pp->name, ep->name);
    ret = DDS_RETCODE_UNSUPPORTED;
  }
  ddsi_xqos_fini (&qos);
  return ret;
}

dds_return_t ddsi_set_static_system (struct ddsi_domaingv *gv, struct ddsi_static_system *sys)
{
  dds_return_t ret;
  assert (gv->static_system == NULL);
#ifdef DDS_HAS_NETWORK_PARTITIONS
  if (gv->config.networkPartitions != NULL)
  {
    GVERROR ("static discovery: network partitions are not supported\n");
    return DDS_RETCODE_UNSUPPORTED;
  }
#endif
#ifdef DDSRT_HAVE_SSM
  if (ddsi_is_ssm_mcaddr (gv, &gv->loc_default_mc))
  {
    /* whether a reader prefers it and the addresses are part of the SEDP data */
    GVERROR ("static discovery: source-specific multicast is not supported\n");
    return DDS_RETCODE_UNSUPPORTED;
  }
#endif
#ifdef DDS_HAS_SECURITY
  if (gv->config.omg_security_configuration != NULL)
  {
    GVERROR ("static discovery: DDS Security is not supported\n");
    return DDS_RETCODE_UNSUPPORTED;
  }
#endif
  for (uint32_t i = 0; i < sys->n_participants; i++)
  {
    const struct ddsi_static_participant * const pp = &sys->participants[i];
    if (pp->n_endpoints > DDSI_STATIC_MAX_ENDPOINTS)
    {
      GVERROR ("static discovery: %s: too many endpoints (%"PRIu32", maximum is %u)\n", pp->name, pp->n_endpoints, DDSI_STATIC_MAX_ENDPOINTS);
      return DDS_RETCODE_BAD_PARAMETER;
    }
    for (uint32_t j = 0; j < pp->n_endpoints; j++)
      if ((ret = check_static_endpoint (gv, pp, &pp->endpoints[j])) != DDS_RETCODE_OK)
        return ret;
  }
  set_digest (gv, sys);
  GVLOG (DDS_LC_CONFIG | DDS_LC_DISCOVERY, "static discovery: %"PRIu32" participants, digest %08"PRIx32"%08"PRIx32"%08"PRIx32"%08"PRIx32"\n",
         sys->n_participants, sys->digest[0], sys->digest[1], sys->digest[2], sys->digest[3]);
  gv->static_system = sys;
  return DDS_RETCODE_OK;
}

const struct ddsi_static_participant *ddsi_lookup_static_participant (const struct ddsi_domaingv *gv, const dds_qos_t *qos)
{
  if (gv->static_system == NULL || !(qos->present & DDSI_QP_ENTITY_NAME))
    return NULL;
  for (uint32_t i = 0; i < gv->static_system->n_participants; i++)
    if (strcmp (gv->static_system->participants[i].name, qos->entity_name) == 0)
      return &gv->static_system->participants[i];
  return NULL;
}

/************** LOCAL PARTICIPANTS **************/

struct ddsi_static_pp_state *ddsi_static_pp_state_new (const struct ddsi_domaingv *gv, const dds_qos_t *qos)
{
  const struct ddsi_static_participant *def = ddsi_lookup_static_participant (gv, qos);
  if (def == NULL)
    return NULL;
  struct ddsi_static_pp_state *st = ddsrt_malloc (sizeof (*st));
  st->def = def;
  /* allocating 0 bytes is allowed, but + 1 saves worrying about what comes out */
  st->eps = ddsrt_calloc (def->n_endpoints + 1, sizeof (*st->eps));
  st->announced = ddsrt_calloc (def->n_endpoints + 1, sizeof (*st->announced));
  return st;
}

void ddsi_static_pp_state_free (struct ddsi_static_pp_state *st)
{
  if (st == NULL)
    return;
  ddsrt_free (st->eps);
  ddsrt_free (st->announced);
  ddsrt_free (st);
}

void ddsi_static_add_to_spdp (const struct ddsi_participant *pp, ddsi_plist_t *dst)
{
  const struct ddsi_static_pp_state * const st = pp->static_state;
  if (st == NULL)
    return;
  const struct ddsi_static_system * const sys = pp->e.gv->static_system;
  ddsi_static_discovery_info_t * const info = &dst->cyclone_static_discovery;
  DDSRT_STATIC_ASSERT (sizeof (info->digest) == sizeof (sys->digest));
  dst->present |= PP_CYCLONE_STATIC_DISCOVERY;
  memcpy (info->digest, sys->digest, sizeof (info->digest));
  info->participant = (uint32_t) (st->def - sys->participants);
  info->endpoints.n = st->def->n_endpoints;
  info->endpoints.states = (info->endpoints.n == 0) ? NULL : ddsrt_memdup (st->announced, info->endpoints.n * sizeof (*st->announced));
}

dds_return_t ddsi_static_check_spdp_size (const struct ddsi_participant *pp)
{
  /* The size doesn't depend on which endpoints exist, so checking it once is sufficient */
  const struct ddsi_static_pp_state * const st = pp->static_state;
  struct ddsi_domaingv * const gv = pp->e.gv;
  if (st == NULL)
    return DDS_RETCODE_OK;

  /* RTPS header, INFO_DST, INFO_TS, DATA with an (optional) inline QoS for the status info */
  const uint32_t overhead = 20 + 16 + 12 + 24 + 12;
  ddsi_plist_t ps;
  struct ddsi_participant_builtin_topic_data_locators locs;
  struct ddsi_serdata *serdata;
  ddsi_get_participant_builtin_topic_data (pp, &ps, &locs);
  dds_return_t ret = ddsi_serdata_from_sample_err (&serdata, gv->spdp_type, SDK_DATA, &ps);
  ddsi_plist_fini (&ps);
  if (ret != DDS_RETCODE_OK)
    return ret;
  const uint32_t size = overhead + ddsi_serdata_size (serdata);
  ddsi_serdata_unref (serdata);
  if (size > gv->config.max_msg_size)
  {
    GVERROR ("static discovery: %s: discovery message for %"PRIu32" endpoints requires %"PRIu32" bytes, but General/MaxMessageSize is %"PRIu32" bytes\n",
             st->def->name, st->def->n_endpoints, size, gv->config.max_msg_size);
    return DDS_RETCODE_OUT_OF_RESOURCES;
  }
  return DDS_RETCODE_OK;
}

static uint32_t get_endpoint_index (const struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep)
{
  assert (pp->static_state != NULL);
  const struct ddsi_static_participant * const def = pp->static_state->def;
  assert (def->endpoints <= ep && ep < def->endpoints + def->n_endpoints);
  return (uint32_t) (ep - def->endpoints);
}

dds_return_t ddsi_claim_static_endpoint (struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep)
{
  struct local_endpoint_state * const lep = &pp->static_state->eps[get_endpoint_index (pp, ep)];
  dds_return_t ret = DDS_RETCODE_OK;
  ddsrt_mutex_lock (&pp->e.lock);
  if (lep->claimed)
    ret = DDS_RETCODE_PRECONDITION_NOT_MET;
  else
  {
    lep->claimed = true;
    lep->entityid.u = 0;
  }
  ddsrt_mutex_unlock (&pp->e.lock);
  return ret;
}

void ddsi_unclaim_static_endpoint (struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep)
{
  struct local_endpoint_state * const lep = &pp->static_state->eps[get_endpoint_index (pp, ep)];
  ddsrt_mutex_lock (&pp->e.lock);
  assert (lep->claimed);
  lep->claimed = false;
  lep->entityid.u = 0;
  ddsrt_mutex_unlock (&pp->e.lock);
}

void ddsi_bind_static_endpoint (struct ddsi_participant *pp, const struct ddsi_static_endpoint *ep, ddsi_entityid_t entityid)
{
  struct local_endpoint_state * const lep = &pp->static_state->eps[get_endpoint_index (pp, ep)];
  ddsrt_mutex_lock (&pp->e.lock);
  assert (lep->claimed && lep->entityid.u == 0);
  lep->entityid = entityid;
  ddsrt_mutex_unlock (&pp->e.lock);
}

static bool lookup_local_endpoint_locked (const struct ddsi_static_pp_state *st, ddsi_entityid_t entityid, uint32_t *idx)
{
  for (uint32_t i = 0; i < st->def->n_endpoints; i++)
  {
    if (st->eps[i].claimed && st->eps[i].entityid.u == entityid.u)
    {
      *idx = i;
      return true;
    }
  }
  return false;
}

static void announce_endpoint (struct ddsi_participant *pp, ddsi_entityid_t entityid, const dds_qos_t *xqos, uint32_t flags)
{
  struct ddsi_static_pp_state * const st = pp->static_state;
  if (st == NULL)
    return;

  if (ddsi_is_keyed_endpoint_entityid (entityid))
    flags |= DDSI_STATIC_EPSTATE_KEYED;
  /* Only the first one matters for a writer */
  assert (xqos->present & DDSI_QP_DATA_REPRESENTATION);
  const uint32_t n = ddsi_is_writer_entityid (entityid) ? 1 : xqos->data_representation.value.n;
  assert (n <= xqos->data_representation.value.n);
  for (uint32_t i = 0; i < n; i++)
  {
    switch (xqos->data_representation.value.ids[i])
    {
      case DDS_DATA_REPRESENTATION_XCDR1: flags |= DDSI_STATIC_EPSTATE_XCDR1; break;
      case DDS_DATA_REPRESENTATION_XCDR2: flags |= DDSI_STATIC_EPSTATE_XCDR2; break;
      default: break;
    }
  }

  bool changed = false;
  uint32_t idx;
  ddsrt_mutex_lock (&pp->e.lock);
  if (lookup_local_endpoint_locked (st, entityid, &idx))
  {
    const uint32_t newst = (entityid.u & ~(uint32_t) 0xff) | flags;
    changed = (st->announced[idx] != newst);
    st->announced[idx] = newst;
  }
  ddsrt_mutex_unlock (&pp->e.lock);
  if (changed)
    ddsi_update_participant_spdp (pp);
}

void ddsi_static_announce_writer (struct ddsi_writer *wr)
{
  announce_endpoint (wr->c.pp, wr->e.guid.entityid, wr->xqos, 0);
}

void ddsi_static_announce_reader (struct ddsi_reader *rd)
{
  announce_endpoint (rd->c.pp, rd->e.guid.entityid, rd->xqos, rd->request_keyhash ? DDSI_STATIC_EPSTATE_REQUESTS_KEYHASH : 0);
}

void ddsi_static_retract_endpoint (struct ddsi_participant *pp, const ddsi_guid_t *guid)
{
  struct ddsi_static_pp_state * const st = pp->static_state;
  if (st == NULL)
    return;
  bool changed = false;
  uint32_t idx;
  ddsrt_mutex_lock (&pp->e.lock);
  if (lookup_local_endpoint_locked (st, guid->entityid, &idx))
  {
    changed = (st->announced[idx] != 0);
    st->announced[idx] = 0;
    st->eps[idx].claimed = false;
    st->eps[idx].entityid.u = 0;
  }
  ddsrt_mutex_unlock (&pp->e.lock);
  if (changed)
    ddsi_update_participant_spdp (pp);
}

/************** PROXY PARTICIPANTS **************/

static bool epstate_valid (uint32_t state)
{
  /* unknown flags are ignored */
  return state == 0 || ((state >> 8) != 0 && (state & (DDSI_STATIC_EPSTATE_XCDR1 | DDSI_STATIC_EPSTATE_XCDR2)) != 0);
}

static ddsi_entityid_t epstate_to_entityid (uint32_t state, bool is_writer)
{
  uint32_t kind;
  if (state & DDSI_STATIC_EPSTATE_KEYED)
    kind = is_writer ? DDSI_ENTITYID_KIND_WRITER_WITH_KEY : DDSI_ENTITYID_KIND_READER_WITH_KEY;
  else
    kind = is_writer ? DDSI_ENTITYID_KIND_WRITER_NO_KEY : DDSI_ENTITYID_KIND_READER_NO_KEY;
  return (ddsi_entityid_t) { .u = (state & ~(uint32_t) 0xff) | DDSI_ENTITYID_SOURCE_USER | kind };
}

static const struct ddsi_static_participant *get_proxypp_def (const struct ddsi_domaingv *gv, const ddsi_static_discovery_info_t *info)
{
  const struct ddsi_static_system * const sys = gv->static_system;
  if (info->participant >= sys->n_participants)
    return NULL;
  const struct ddsi_static_participant * const def = &sys->participants[info->participant];
  if (info->endpoints.n != def->n_endpoints)
    return NULL;
  for (uint32_t i = 0; i < info->endpoints.n; i++)
    if (!epstate_valid (info->endpoints.states[i]))
      return NULL;
  return def;
}

struct ddsi_static_proxypp_state *ddsi_static_proxypp_state_new (const struct ddsi_domaingv *gv, const ddsi_guid_t *ppguid, const ddsi_plist_t *datap)
{
  if (gv->static_system == NULL || !(datap->present & PP_CYCLONE_STATIC_DISCOVERY))
    return NULL;
  const ddsi_static_discovery_info_t * const info = &datap->cyclone_static_discovery;
  if (memcmp (info->digest, gv->static_system->digest, sizeof (info->digest)) != 0)
  {
    GVWARNING ("static discovery: participant "PGUIDFMT" uses a different system definition, falling back to dynamic discovery\n", PGUID (*ppguid));
    return NULL;
  }
  const struct ddsi_static_participant * const def = get_proxypp_def (gv, info);
  if (def == NULL)
  {
    GVWARNING ("static discovery: invalid data from participant "PGUIDFMT"\n", PGUID (*ppguid));
    return NULL;
  }
  struct ddsi_static_proxypp_state *st = ddsrt_malloc (sizeof (*st));
  st->def = def;
  st->known = ddsrt_calloc (def->n_endpoints + 1, sizeof (*st->known));
  return st;
}

void ddsi_static_proxypp_state_free (struct ddsi_static_proxypp_state *st)
{
  if (st == NULL)
    return;
  ddsrt_free (st->known);
  ddsrt_free (st);
}

static void delete_proxy_endpoint (const struct ddsi_receiver_state *rst, const struct ddsi_proxy_participant *proxypp, const struct ddsi_static_endpoint *ep, uint32_t state, ddsrt_wctime_t timestamp)
{
  struct ddsi_domaingv * const gv = rst->gv;
  ddsi_plist_t data;
  ddsi_plist_init_empty (&data);
  data.present |= PP_ENDPOINT_GUID;
  data.endpoint_guid.prefix = proxypp->e.guid.prefix;
  data.endpoint_guid.entityid = epstate_to_entityid (state, ep->is_writer);
  GVLOGDISC ("static discovery: dead %s", ep->name);
  ddsi_handle_sedp_dead_endpoint (rst, &data, ep->is_writer ? SEDP_KIND_WRITER : SEDP_KIND_READER, timestamp);
  ddsi_plist_fini (&data);
}

static void create_proxy_endpoint (const struct ddsi_receiver_state *rst, const struct ddsi_proxy_participant *proxypp, const struct ddsi_static_endpoint *ep, uint32_t state, ddsrt_wctime_t timestamp)
{
  /* Construct the data SEDP would have given us and treat it as such */
  struct ddsi_domaingv * const gv = rst->gv;
  ddsi_plist_t data;
  ddsi_plist_init_empty (&data);
  data.present |= PP_ENDPOINT_GUID;
  data.endpoint_guid.prefix = proxypp->e.guid.prefix;
  data.endpoint_guid.entityid = epstate_to_entityid (state, ep->is_writer);
  if (!ep->is_writer && (state & DDSI_STATIC_EPSTATE_REQUESTS_KEYHASH))
  {
    data.present |= PP_CYCLONE_REQUESTS_KEYHASH;
    data.cyclone_requests_keyhash = 1;
  }

  dds_qos_t * const xqos = &data.qos;
  xqos->present |= DDSI_QP_TOPIC_NAME | DDSI_QP_TYPE_NAME | DDSI_QP_ENTITY_NAME | DDSI_QP_DATA_REPRESENTATION;
  xqos->topic_name = ddsrt_strdup (ep->topic_name);
  xqos->type_name = ddsrt_strdup (ep->type_name);
  xqos->entity_name = ddsrt_strdup (ep->name);
  xqos->data_representation.value.n = 0;
  xqos->data_representation.value.ids = ddsrt_malloc (2 * sizeof (*xqos->data_representation.value.ids));
  if (state & DDSI_STATIC_EPSTATE_XCDR1)
    xqos->data_representation.value.ids[xqos->data_representation.value.n++] = DDS_DATA_REPRESENTATION_XCDR1;
  if (state & DDSI_STATIC_EPSTATE_XCDR2)
    xqos->data_representation.value.ids[xqos->data_representation.value.n++] = DDS_DATA_REPRESENTATION_XCDR2;
  /* The defaults here are those used for creating the endpoint on the remote node, some of which
     are different from what one must assume when an SEDP message doesn't mention a setting */
  ddsi_xqos_mergein_missing (xqos, ep->qos, ~(uint64_t)0);
  ddsi_xqos_mergein_missing (xqos, ep->is_writer ? &ddsi_default_qos_writer : &ddsi_default_qos_reader, ~(uint64_t)0);

  GVLOGDISC ("static discovery: alive");
  ddsi_handle_sedp_alive_endpoint (rst, 0, &data, ep->is_writer ? SEDP_KIND_WRITER : SEDP_KIND_READER, proxypp->vendor, timestamp);
  ddsi_plist_fini (&data);
}

void ddsi_static_update_proxy_endpoints (const struct ddsi_receiver_state *rst, struct ddsi_proxy_participant *proxypp, const ddsi_plist_t *datap, ddsrt_wctime_t timestamp)
{
  struct ddsi_domaingv * const gv = rst->gv;
  struct ddsi_static_proxypp_state * const st = proxypp->static_state;
  if (st == NULL)
    return;
  const ddsi_static_discovery_info_t * const info = &datap->cyclone_static_discovery;
  if (!(datap->present & PP_CYCLONE_STATIC_DISCOVERY) ||
      memcmp (info->digest, gv->static_system->digest, sizeof (info->digest)) != 0 ||
      get_proxypp_def (gv, info) != st->def)
  {
    GVWARNING ("static discovery: ignoring invalid update from participant "PGUIDFMT"\n", PGUID (proxypp->e.guid));
    return;
  }
  for (uint32_t i = 0; i < info->endpoints.n; i++)
  {
    if (info->endpoints.states[i] == st->known[i])
      continue;
    if (st->known[i] != 0)
      delete_proxy_endpoint (rst, proxypp, &st->def->endpoints[i], st->known[i], timestamp);
    if (info->endpoints.states[i] != 0)
      create_proxy_endpoint (rst, proxypp, &st->def->endpoints[i], info->endpoints.states[i], timestamp);
    st->known[i] = info->endpoints.states[i];
  }
}

bool ddsi_static_suppress_sedp (const struct ddsi_participant *pp, const struct ddsi_proxy_participant *proxypp, ddsi_entityid_t entityid)
{
  if (pp->static_state == NULL || proxypp->static_state == NULL)
    return false;
  switch (entityid.u)
  {
    case DDSI_ENTITYID_SEDP_BUILTIN_PUBLICATIONS_WRITER:
    case DDSI_ENTITYID_SEDP_BUILTIN_PUBLICATIONS_READER:
    case DDSI_ENTITYID_SEDP_BUILTIN_SUBSCRIPTIONS_WRITER:
    case DDSI_ENTITYID_SEDP_BUILTIN_SUBSCRIPTIONS_READER:
      return true;
    default:
      return false;
  }
}

bool ddsi_static_await_sedp (const struct ddsi_participant *pp, const struct ddsi_proxy_endpoint_common *c)
{
  if (pp->static_state != NULL)
    return false;
  const bool pending = (ddsrt_atomic_ld32 (&c->sedp_pending) != 0);
  ddsrt_atomic_fence_acq ();
  return pending;
}

bool ddsi_static_ignore_type (const struct ddsi_participant *pp, const struct ddsi_proxy_participant *proxypp)
{
  return pp->static_state != NULL && proxypp->static_state != NULL;
}
