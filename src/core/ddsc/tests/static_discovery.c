// Copyright(c) 2026 ZettaScale Technology and others
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <string.h>

#include "CUnit/Theory.h"
#include "dds/dds.h"
#include "dds/ddsrt/atomics.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/process.h"
#include "dds/ddsrt/string.h"
#include "dds/ddsi/ddsi_domaingv.h"
#include "dds/ddsi/ddsi_plist.h"
#include "ddsi__plist.h"
#include "ddsi__static_discovery.h"
#include "dds__sysdef_parser.h"
#include "dds__sysdef_static.h"
#include "test_util.h"

#include "DataRepresentationTypes.h"
#include "Space.h"

#define PUBAPP "apps::pubapp::pp"
#define SUBAPP "apps::subapp::pp"

/* pubapp has one writer for each topic, subapp has one reader for each topic.  EXTRA_QOS is for
   introducing a difference between two definitions. */
#define SYSDEF(EXTRA_QOS) \
  "<dds>" \
  "<types>" \
    "<external_type_ref name=\"Space::Type1\"/>" \
    "<external_type_ref name=\"Space::Type3\"/>" \
    "<external_type_ref name=\"DataRepresentationTypes::TypeMutable\"/>" \
  "</types>" \
  "<qos_library name=\"q\">" \
    "<qos_profile name=\"base\">" \
      "<topic_qos><durability><kind>TRANSIENT_LOCAL_DURABILITY_QOS</kind></durability></topic_qos>" \
      "<datawriter_qos>" \
        "<reliability><kind>RELIABLE_RELIABILITY_QOS</kind><max_blocking_time><sec>1</sec><nanosec>0</nanosec></max_blocking_time></reliability>" \
        "<transport_priority><value>3</value></transport_priority>" \
      "</datawriter_qos>" \
      "<datareader_qos>" \
        "<reliability><kind>RELIABLE_RELIABILITY_QOS</kind><max_blocking_time><sec>1</sec><nanosec>0</nanosec></max_blocking_time></reliability>" \
      "</datareader_qos>" \
    "</qos_profile>" \
    "<qos_profile name=\"derived\" base_name=\"q::base\">" \
      "<datawriter_qos>" \
        "<reliability><kind>RELIABLE_RELIABILITY_QOS</kind><max_blocking_time><sec>1</sec><nanosec>0</nanosec></max_blocking_time></reliability>" \
        "<transport_priority><value>7</value></transport_priority>" EXTRA_QOS \
      "</datawriter_qos>" \
    "</qos_profile>" \
  "</qos_library>" \
  "<domain_library name=\"d\"><domain name=\"zero\" domain_id=\"0\"/><domain name=\"nine\" domain_id=\"9\"/></domain_library>" \
  "<domain_participant_library name=\"pps\">" \
    "<domain_participant name=\"base\" domain_ref=\"d::zero\">" \
      "<register_type name=\"T1\" type_ref=\"Space::Type1\"/>" \
      "<register_type name=\"T3\" type_ref=\"Space::Type3\"/>" \
      "<register_type name=\"TM\" type_ref=\"DataRepresentationTypes::TypeMutable\"/>" \
      "<topic name=\"keyed\" register_type_ref=\"T1\"><topic_qos base_name=\"q::base\"/></topic>" \
      "<topic name=\"keyless\" register_type_ref=\"T3\"/>" \
      "<topic name=\"mutable\" register_type_ref=\"TM\"/>" \
    "</domain_participant>" \
  "</domain_participant_library>" \
  "<application_library name=\"apps\">" \
    "<application name=\"pubapp\">" \
      "<domain_participant name=\"pp\" base_name=\"pps::base\">" \
        "<publisher name=\"pub\">" \
          "<publisher_qos><partition><name><element>part</element></name></partition></publisher_qos>" \
          "<data_writer name=\"wr1\" topic_ref=\"keyed\"><datawriter_qos base_name=\"q::derived\"/></data_writer>" \
          "<data_writer name=\"wr3\" topic_ref=\"keyless\"><datawriter_qos base_name=\"q::base\"/></data_writer>" \
          "<data_writer name=\"wrm\" topic_ref=\"mutable\"><datawriter_qos base_name=\"q::base\"/></data_writer>" \
        "</publisher>" \
      "</domain_participant>" \
      "<domain_participant name=\"other_domain\" domain_ref=\"d::nine\"/>" \
    "</application>" \
    "<application name=\"subapp\">" \
      "<domain_participant name=\"pp\" base_name=\"pps::base\">" \
        "<subscriber name=\"sub\">" \
          "<subscriber_qos><partition><name><element>part</element></name></partition></subscriber_qos>" \
          "<data_reader name=\"rd1\" topic_ref=\"keyed\"><datareader_qos base_name=\"q::derived\"/></data_reader>" \
          "<data_reader name=\"rd3\" topic_ref=\"keyless\"><datareader_qos base_name=\"q::base\"/></data_reader>" \
          "<data_reader name=\"rdm\" topic_ref=\"mutable\"><datareader_qos base_name=\"q::base\"/></data_reader>" \
        "</subscriber>" \
      "</domain_participant>" \
    "</application>" \
  "</application_library>" \
  "</dds>"

#define SYSDEF_A SYSDEF("")
#define SYSDEF_B SYSDEF("<latency_budget><duration><sec>0</sec><nanosec>1000</nanosec></duration></latency_budget>")

static ddsrt_atomic_uint32_t sedp_count;

static void count_sedp (void *arg, const dds_log_data_t *data)
{
  /* "SEDP ST..." is logged on receiving a message containing endpoint discovery data */
  (void) arg;
  if (strstr (data->message, "SEDP ST") != NULL)
    ddsrt_atomic_inc32 (&sedp_count);
}

static dds_entity_t create_domain (dds_domainid_t id, const char *sysdef, const char *extra)
{
  /* The topic names are fixed, the tag prevents interference by tests running in parallel */
  char *config;
  (void) ddsrt_asprintf (&config,
    "<Discovery><ExternalDomainId>0</ExternalDomainId><Tag>static_discovery_%"PRIdPID"</Tag>%s%s%s</Discovery><Tracing><Category>discovery</Category></Tracing>%s",
    ddsrt_getpid (), sysdef ? "<SystemDefinition><![CDATA[" : "", sysdef ? sysdef : "", sysdef ? "]]></SystemDefinition>" : "", extra);
  dds_entity_t dom = test_create_domain_from_env (id, config);
  ddsrt_free (config);
  return dom;
}

static dds_entity_t create_participant (dds_domainid_t id, const char *name)
{
  dds_qos_t *qos = dds_create_qos ();
  if (name)
    dds_qset_entity_name (qos, name);
  dds_entity_t pp = dds_create_participant (id, qos, NULL);
  CU_ASSERT_GT_FATAL (pp, 0);
  dds_delete_qos (qos);
  return pp;
}

static dds_entity_t create_topic (dds_entity_t pp, const dds_topic_descriptor_t *desc, const char *name)
{
  dds_entity_t tp = dds_create_topic (pp, desc, name, NULL, NULL);
  CU_ASSERT_GT_FATAL (tp, 0);
  return tp;
}

static void wait_matched (dds_entity_t ep, bool is_writer, uint32_t count)
{
  const dds_time_t tend = dds_time () + DDS_SECS (10);
  uint32_t current;
  do {
    dds_return_t rc;
    if (is_writer) {
      dds_publication_matched_status_t st;
      rc = dds_get_publication_matched_status (ep, &st);
      current = st.current_count;
    } else {
      dds_subscription_matched_status_t st;
      rc = dds_get_subscription_matched_status (ep, &st);
      current = st.current_count;
    }
    CU_ASSERT_EQ_FATAL (rc, 0);
    if (current != count)
      dds_sleepfor (DDS_MSECS (5));
  } while (current != count && dds_time () < tend);
  CU_ASSERT_EQ_FATAL (current, count);
}

static void take_one_type1 (dds_entity_t rd, int32_t key, int32_t value)
{
  const dds_time_t tend = dds_time () + DDS_SECS (10);
  Space_Type1 s;
  void *raw = &s;
  dds_sample_info_t si;
  dds_return_t n;
  while ((n = dds_take (rd, &raw, &si, 1, 1)) == 0 && dds_time () < tend)
    dds_sleepfor (DDS_MSECS (5));
  CU_ASSERT_EQ_FATAL (n, 1);
  CU_ASSERT_FATAL (si.valid_data);
  CU_ASSERT_EQ (s.long_1, key);
  CU_ASSERT_EQ (s.long_2, value);
}

static dds_return_t get_static_system (const char *xml, uint32_t domain_id, struct ddsi_static_system **sys)
{
  struct dds_sysdef_system *sysdef;
  dds_return_t rc = dds_sysdef_read (xml, &sysdef, SYSDEF_SCOPE_ALL_LIB);
  if (rc != DDS_RETCODE_OK)
    return rc;
  rc = dds_sysdef_get_static_system (sysdef, domain_id, sys);
  dds_sysdef_fini_sysdef (sysdef);
  return rc;
}

CU_Test (ddsc_static_discovery, resolve)
{
  struct ddsi_static_system *sys = NULL;
  dds_return_t rc = get_static_system (SYSDEF_A, 0, &sys);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  CU_ASSERT_EQ_FATAL (sys->n_participants, 2);
  CU_ASSERT_STREQ (sys->participants[0].name, PUBAPP);
  CU_ASSERT_STREQ (sys->participants[1].name, SUBAPP);
  CU_ASSERT_EQ_FATAL (sys->participants[0].n_endpoints, 3);
  CU_ASSERT_EQ_FATAL (sys->participants[1].n_endpoints, 3);

  const struct ddsi_static_endpoint *wr1 = &sys->participants[0].endpoints[0];
  CU_ASSERT_STREQ (wr1->name, "pub::wr1");
  CU_ASSERT (wr1->is_writer);
  CU_ASSERT_STREQ (wr1->topic_name, "keyed");
  CU_ASSERT_STREQ (wr1->type_name, "Space::Type1");
  int32_t prio;
  dds_reliability_kind_t rel;
  dds_durability_kind_t dur;
  uint32_t nparts;
  char **parts;
  /* own profile, topic, publisher */
  CU_ASSERT_FATAL (dds_qget_transport_priority (wr1->qos, &prio));
  CU_ASSERT_EQ (prio, 7);
  CU_ASSERT_FATAL (dds_qget_reliability (wr1->qos, &rel, NULL));
  CU_ASSERT_EQ (rel, DDS_RELIABILITY_RELIABLE);
  CU_ASSERT_FATAL (dds_qget_durability (wr1->qos, &dur));
  CU_ASSERT_EQ (dur, DDS_DURABILITY_TRANSIENT_LOCAL);
  CU_ASSERT_FATAL (dds_qget_partition (wr1->qos, &nparts, &parts));
  CU_ASSERT_EQ_FATAL (nparts, 1);
  CU_ASSERT_STREQ (parts[0], "part");
  dds_free (parts[0]);
  dds_free (parts);

  const struct ddsi_static_endpoint *rd3 = &sys->participants[1].endpoints[1];
  CU_ASSERT_STREQ (rd3->name, "sub::rd3");
  CU_ASSERT (!rd3->is_writer);
  CU_ASSERT (!dds_qget_durability (rd3->qos, &dur));
  /* via the base of the profile */
  const struct ddsi_static_endpoint *rd1 = &sys->participants[1].endpoints[0];
  CU_ASSERT_STREQ (rd1->name, "sub::rd1");
  CU_ASSERT_FATAL (dds_qget_reliability (rd1->qos, &rel, NULL));
  CU_ASSERT_EQ (rel, DDS_RELIABILITY_RELIABLE);
  ddsi_static_system_free (sys);

  rc = get_static_system (SYSDEF_A, 9, &sys);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  CU_ASSERT_EQ_FATAL (sys->n_participants, 1);
  CU_ASSERT_STREQ (sys->participants[0].name, "apps::pubapp::other_domain");
  ddsi_static_system_free (sys);
}

CU_Test (ddsc_static_discovery, resolve_invalid)
{
#define TYPES "<types><external_type_ref name=\"T\"/></types>"
#define DOMAINS "<domain_library name=\"d\"><domain name=\"d\" domain_id=\"0\"><register_type name=\"T\" type_ref=\"T\"/><topic name=\"t\" register_type_ref=\"T\"/></domain></domain_library>"
#define APP(x) "<application_library name=\"l\"><application name=\"a\">" x "</application></application_library>"
#define WRITER "<data_writer name=\"w\" topic_ref=\"t\"/>"
#define PUB(x) "<publisher name=\"p\">" x "</publisher>"
  static const char *defs[] = {
    /* no domain */
    "<dds>" APP ("<domain_participant name=\"pp\"/>") "</dds>",
    /* duplicate participant */
    "<dds>" TYPES DOMAINS APP ("<domain_participant name=\"pp\" domain_ref=\"d::d\"/><domain_participant name=\"pp\" domain_ref=\"d::d\"/>") "</dds>",
    /* duplicate writer */
    "<dds>" TYPES DOMAINS APP ("<domain_participant name=\"pp\" domain_ref=\"d::d\">" PUB (WRITER WRITER) "</domain_participant>") "</dds>",
    /* writer is also in the base participant */
    "<dds>" TYPES DOMAINS
      "<domain_participant_library name=\"b\"><domain_participant name=\"b\" domain_ref=\"d::d\">" PUB (WRITER) "</domain_participant></domain_participant_library>"
      APP ("<domain_participant name=\"pp\" base_name=\"b::b\">" PUB (WRITER) "</domain_participant>") "</dds>"
  };
  for (size_t i = 0; i < sizeof (defs) / sizeof (defs[0]); i++)
  {
    struct ddsi_static_system *sys = NULL;
    tprintf ("definition %d\n", (int) i);
    dds_return_t rc = get_static_system (defs[i], 0, &sys);
    CU_ASSERT_NEQ (rc, DDS_RETCODE_OK);
  }
#undef PUB
#undef WRITER
#undef APP
#undef DOMAINS
#undef TYPES
}

CU_TheoryDataPoints (ddsc_static_discovery, basic) = {
  /* system definition for first, second domain */
  CU_DataPoints (const char *, SYSDEF_A, SYSDEF_A, SYSDEF_A, NULL),
  CU_DataPoints (const char *, SYSDEF_A, SYSDEF_B, NULL,     NULL),
  /* second participant is in the definition */
  CU_DataPoints (bool,         true,     true,     false,    false),
  CU_DataPoints (bool,         false,    true,     true,     true)
};

CU_Theory ((const char *def1, const char *def2, bool pp_in_def, bool expect_sedp), ddsc_static_discovery, basic, .timeout = 60)
{
  /* Static, different definitions, static with dynamic, fully dynamic; the only difference should
     be the presence of SEDP messages */
  dds_return_t rc;
  ddsrt_atomic_st32 (&sedp_count, 0);
  dds_set_trace_sink (&count_sedp, NULL);
  const dds_entity_t dom1 = create_domain (0, def1, "");
  const dds_entity_t dom2 = create_domain (1, def2, "");
  CU_ASSERT_GT_FATAL (dom1, 0);
  CU_ASSERT_GT_FATAL (dom2, 0);
  const dds_entity_t pp1 = create_participant (0, PUBAPP);
  const dds_entity_t pp2 = create_participant (1, pp_in_def ? SUBAPP : NULL);

  static const struct { const char *name; const dds_topic_descriptor_t *desc; } topics[] = {
    { "keyed", &Space_Type1_desc },
    { "keyless", &Space_Type3_desc },
    { "mutable", &DataRepresentationTypes_TypeMutable_desc }
  };
  dds_entity_t wr[3], rd[3];
  dds_qos_t *qos = dds_create_qos ();
  if (def1 == NULL || !pp_in_def)
  {
    /* the QoS from the definition */
    dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (1));
    dds_qset_partition1 (qos, "part");
  }
  for (int i = 0; i < 3; i++)
  {
    const dds_entity_t tp1 = create_topic (pp1, topics[i].desc, topics[i].name);
    const dds_entity_t tp2 = create_topic (pp2, topics[i].desc, topics[i].name);
    if (def1 == NULL || !pp_in_def)
      dds_qset_durability (qos, (i == 0) ? DDS_DURABILITY_TRANSIENT_LOCAL : DDS_DURABILITY_VOLATILE);
    dds_entity_t pub = pp1, sub = pp2;
    if (def1 == NULL)
      pub = dds_create_publisher (pp1, qos, NULL);
    if (!pp_in_def)
      sub = dds_create_subscriber (pp2, qos, NULL);
    wr[i] = dds_create_writer (pub, tp1, (def1 == NULL) ? qos : NULL, NULL);
    CU_ASSERT_GT_FATAL (wr[i], 0);
    rd[i] = dds_create_reader (sub, tp2, pp_in_def ? NULL : qos, NULL);
    CU_ASSERT_GT_FATAL (rd[i], 0);
  }
  dds_delete_qos (qos);
  for (int i = 0; i < 3; i++)
  {
    wait_matched (wr[i], true, 1);
    wait_matched (rd[i], false, 1);
  }

  rc = dds_write (wr[0], &(Space_Type1){ 1, 2, 3 });
  CU_ASSERT_EQ_FATAL (rc, 0);
  take_one_type1 (rd[0], 1, 2);
  rc = dds_write (wr[1], &(Space_Type3){ 1, 2, 3 });
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = dds_write (wr[2], &(DataRepresentationTypes_TypeMutable){ 4 });
  CU_ASSERT_EQ_FATAL (rc, 0);
  for (int i = 0; i < 3; i++)
  {
    rc = dds_wait_for_acks (wr[i], DDS_SECS (10));
    CU_ASSERT_EQ_FATAL (rc, 0);
  }

  /* the QoS in the definition must be visible in the discovery data */
  if (def1 != NULL)
  {
    dds_instance_handle_t ih;
    rc = dds_get_matched_publications (rd[0], &ih, 1);
    CU_ASSERT_EQ_FATAL (rc, 1);
    dds_builtintopic_endpoint_t *ep = dds_get_matched_publication_data (rd[0], ih);
    CU_ASSERT_NEQ_FATAL (ep, NULL);
    int32_t prio = 0;
    CU_ASSERT (dds_qget_transport_priority (ep->qos, &prio));
    CU_ASSERT_EQ (prio, 7);
    CU_ASSERT_STREQ (ep->topic_name, "keyed");
    CU_ASSERT_STREQ (ep->type_name, "Space::Type1");
    dds_builtintopic_free_endpoint (ep);
  }

  rc = dds_delete (dom1);
  CU_ASSERT_EQ_FATAL (rc, 0);
  for (int i = 0; i < 3; i++)
    wait_matched (rd[i], false, 0);
  rc = dds_delete (dom2);
  CU_ASSERT_EQ_FATAL (rc, 0);
  dds_set_trace_sink (NULL, NULL);
  if (expect_sedp)
    CU_ASSERT_GT (ddsrt_atomic_ld32 (&sedp_count), 0);
  else
    CU_ASSERT_EQ (ddsrt_atomic_ld32 (&sedp_count), 0);
}

static void do_endpoint_lifecycle (const char *extra)
{
  dds_return_t rc;
  const dds_entity_t dom1 = create_domain (0, SYSDEF_A, extra);
  dds_entity_t dom2 = create_domain (1, SYSDEF_A, extra);
  CU_ASSERT_GT_FATAL (dom1, 0);
  CU_ASSERT_GT_FATAL (dom2, 0);
  const dds_entity_t pp1 = create_participant (0, PUBAPP);
  dds_entity_t pp2 = create_participant (1, SUBAPP);
  const dds_entity_t tp1 = create_topic (pp1, &Space_Type1_desc, "keyed");
  dds_entity_t tp2 = create_topic (pp2, &Space_Type1_desc, "keyed");

  /* A writer must not wait for a reader that is in the definition but doesn't exist */
  dds_entity_t wr = dds_create_writer (pp1, tp1, NULL, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  rc = dds_write (wr, &(Space_Type1){ 1, 0, 0 });
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = dds_wait_for_acks (wr, DDS_SECS (10));
  CU_ASSERT_EQ_FATAL (rc, 0);

  /* Late-joining, transient-local reader; and repeat that */
  dds_entity_t rd = 0;
  for (int32_t i = 0; i < 5; i++)
  {
    rd = dds_create_reader (pp2, tp2, NULL, NULL);
    CU_ASSERT_GT_FATAL (rd, 0);
    take_one_type1 (rd, 1, i);
    wait_matched (wr, true, 1);
    rc = dds_write (wr, &(Space_Type1){ 1, i + 1, 0 });
    CU_ASSERT_EQ_FATAL (rc, 0);
    take_one_type1 (rd, 1, i + 1);
    rc = dds_delete (rd);
    CU_ASSERT_EQ_FATAL (rc, 0);
    wait_matched (wr, true, 0);
  }

  /* Same for the writer: a new one restarts at sequence number 1 */
  rd = dds_create_reader (pp2, tp2, NULL, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  take_one_type1 (rd, 1, 5);
  for (int32_t i = 0; i < 5; i++)
  {
    rc = dds_delete (wr);
    CU_ASSERT_EQ_FATAL (rc, 0);
    wr = dds_create_writer (pp1, tp1, NULL, NULL);
    CU_ASSERT_GT_FATAL (wr, 0);
    rc = dds_write (wr, &(Space_Type1){ 10 + i, i, 0 });
    CU_ASSERT_EQ_FATAL (rc, 0);
    dds_sample_info_t si;
    Space_Type1 s;
    void *raw = &s;
    const dds_time_t tend = dds_time () + DDS_SECS (10);
    bool ok = false;
    while (!ok && dds_time () < tend)
    {
      while (dds_take (rd, &raw, &si, 1, 1) == 1)
        ok = ok || (si.valid_data && s.long_1 == 10 + i && s.long_2 == i);
      dds_sleepfor (DDS_MSECS (5));
    }
    CU_ASSERT_FATAL (ok);
  }

  /* Restart of the node */
  rc = dds_delete (dom2);
  CU_ASSERT_EQ_FATAL (rc, 0);
  wait_matched (wr, true, 0);
  dom2 = create_domain (1, SYSDEF_A, extra);
  CU_ASSERT_GT_FATAL (dom2, 0);
  pp2 = create_participant (1, SUBAPP);
  tp2 = create_topic (pp2, &Space_Type1_desc, "keyed");
  rd = dds_create_reader (pp2, tp2, NULL, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  take_one_type1 (rd, 14, 4);

  rc = dds_delete (dom1);
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = dds_delete (dom2);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

CU_Test (ddsc_static_discovery, endpoint_lifecycle, .timeout = 120)
{
  do_endpoint_lifecycle ("");
}

CU_Test (ddsc_static_discovery, endpoint_lifecycle_lossy, .timeout = 180)
{
  /* 20% loss, participant discovery is best-effort and so depends on repeating it */
  do_endpoint_lifecycle ("<Internal><Test><XmitLossiness>200</XmitLossiness></Test></Internal>");
}

CU_Test (ddsc_static_discovery, dynamic_and_static_in_one_process, .timeout = 60)
{
  /* The dynamic participant depends on SEDP for its reader to be discovered by the static one,
     even though there also is a pair of static ones that doesn't use it */
  const dds_entity_t dom1 = create_domain (0, SYSDEF_A, "");
  const dds_entity_t dom2 = create_domain (1, SYSDEF_A, "");
  CU_ASSERT_GT_FATAL (dom1, 0);
  CU_ASSERT_GT_FATAL (dom2, 0);
  const dds_entity_t pp1 = create_participant (0, PUBAPP);
  const dds_entity_t pp2 = create_participant (1, SUBAPP);
  const dds_entity_t pp2dyn = create_participant (1, NULL);
  const dds_entity_t wr = dds_create_writer (pp1, create_topic (pp1, &Space_Type1_desc, "keyed"), NULL, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  const dds_entity_t rd = dds_create_reader (pp2, create_topic (pp2, &Space_Type1_desc, "keyed"), NULL, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (1));
  dds_qset_durability (qos, DDS_DURABILITY_TRANSIENT_LOCAL);
  dds_qset_partition1 (qos, "part");
  const dds_entity_t subdyn = dds_create_subscriber (pp2dyn, qos, NULL);
  CU_ASSERT_GT_FATAL (subdyn, 0);
  const dds_entity_t rddyn = dds_create_reader (subdyn, create_topic (pp2dyn, &Space_Type1_desc, "keyed"), qos, NULL);
  CU_ASSERT_GT_FATAL (rddyn, 0);
  dds_delete_qos (qos);
  wait_matched (wr, true, 2);
  wait_matched (rd, false, 1);
  wait_matched (rddyn, false, 1);
  dds_return_t rc = dds_write (wr, &(Space_Type1){ 1, 2, 3 });
  CU_ASSERT_EQ_FATAL (rc, 0);
  take_one_type1 (rd, 1, 2);
  take_one_type1 (rddyn, 1, 2);
  rc = dds_delete (rddyn);
  CU_ASSERT_EQ_FATAL (rc, 0);
  wait_matched (wr, true, 1);
  /* no change to the static ones as a result of the SEDP data */
  wait_matched (rd, false, 1);
  (void) dds_delete (dom1);
  (void) dds_delete (dom2);
}

CU_Test (ddsc_static_discovery, dynamic_type_validation, .timeout = 60)
{
  /* Dynamic endpoints matching with statically defined ones rely on type information, which
     is not in the system definition and so must be taken from the SEDP data */
  const dds_entity_t dom1 = create_domain (0, SYSDEF_A, "");
  const dds_entity_t dom2 = create_domain (1, SYSDEF_A, "");
  CU_ASSERT_GT_FATAL (dom1, 0);
  CU_ASSERT_GT_FATAL (dom2, 0);
  const dds_entity_t pub = create_participant (0, PUBAPP);
  const dds_entity_t sub = create_participant (1, SUBAPP);
  const dds_entity_t tppub = create_topic (pub, &Space_Type1_desc, "keyed");
  const dds_entity_t tpsub = create_topic (sub, &Space_Type1_desc, "keyed");
  dds_entity_t wr = dds_create_writer (pub, tppub, NULL, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  const dds_entity_t rd = dds_create_reader (sub, tpsub, NULL, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  /* the proxies exist without type information before there is anything dynamic */
  wait_matched (wr, true, 1);
  wait_matched (rd, false, 1);

  const dds_entity_t dyn1 = create_participant (0, NULL);
  const dds_entity_t dyn2 = create_participant (1, NULL);
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (1));
  dds_qset_durability (qos, DDS_DURABILITY_TRANSIENT_LOCAL);
  dds_qset_partition1 (qos, "part");
  dds_qset_type_consistency (qos, DDS_TYPE_CONSISTENCY_ALLOW_TYPE_COERCION, false, false, false, false, true);
  const dds_entity_t dynsub = dds_create_subscriber (dyn2, qos, NULL);
  CU_ASSERT_GT_FATAL (dynsub, 0);
  const dds_entity_t dynrd = dds_create_reader (dynsub, create_topic (dyn2, &Space_Type1_desc, "keyed"), qos, NULL);
  CU_ASSERT_GT_FATAL (dynrd, 0);
  const dds_entity_t dynpub = dds_create_publisher (dyn1, qos, NULL);
  CU_ASSERT_GT_FATAL (dynpub, 0);
  const dds_entity_t dynwr = dds_create_writer (dynpub, create_topic (dyn1, &Space_Type1_desc, "keyed"), qos, NULL);
  CU_ASSERT_GT_FATAL (dynwr, 0);
  dds_delete_qos (qos);

  wait_matched (dynrd, false, 2);
  wait_matched (dynwr, true, 2);
  wait_matched (wr, true, 2);
  wait_matched (rd, false, 2);
  dds_return_t rc = dds_write (wr, &(Space_Type1){ 1, 2, 3 });
  CU_ASSERT_EQ_FATAL (rc, 0);
  take_one_type1 (rd, 1, 2);
  take_one_type1 (dynrd, 1, 2);

  /* now the order in which the SPDP and SEDP data arrive is undefined */
  for (int i = 0; i < 10; i++)
  {
    rc = dds_delete (wr);
    CU_ASSERT_EQ_FATAL (rc, 0);
    wait_matched (dynrd, false, 1);
    wait_matched (rd, false, 1);
    wr = dds_create_writer (pub, tppub, NULL, NULL);
    CU_ASSERT_GT_FATAL (wr, 0);
    wait_matched (dynrd, false, 2);
    wait_matched (rd, false, 2);
    wait_matched (wr, true, 2);
  }
  (void) dds_delete (dom1);
  (void) dds_delete (dom2);
}

CU_Test (ddsc_static_discovery, endpoint_checks)
{
  dds_return_t rc;
  dds_entity_t e;
  const dds_entity_t dom = create_domain (0, SYSDEF_A, "");
  CU_ASSERT_GT_FATAL (dom, 0);
  const dds_entity_t pp = create_participant (0, PUBAPP);
  const dds_entity_t tp = create_topic (pp, &Space_Type1_desc, "keyed");
  dds_qos_t *qos = dds_create_qos ();

  /* not in the definition: topic, kind, name */
  const dds_entity_t tp_other = create_topic (pp, &Space_Type1_desc, "other");
  e = dds_create_writer (pp, tp_other, NULL, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_PRECONDITION_NOT_MET);
  e = dds_create_reader (pp, tp, NULL, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_PRECONDITION_NOT_MET);
  dds_qset_entity_name (qos, "nonsense");
  e = dds_create_writer (pp, tp, qos, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_PRECONDITION_NOT_MET);

  /* different type */
  const dds_entity_t tp_type = create_topic (pp, &Space_Type1_desc, "keyless");
  e = dds_create_writer (pp, tp_type, NULL, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_PRECONDITION_NOT_MET);

  /* contradicting QoS: one that is in the definition, one where it relies on the default */
  dds_reset_qos (qos);
  dds_qset_transport_priority (qos, 6);
  e = dds_create_writer (pp, tp, qos, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_INCONSISTENT_POLICY);
  dds_reset_qos (qos);
  dds_qset_deadline (qos, DDS_SECS (1));
  e = dds_create_writer (pp, tp, qos, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_INCONSISTENT_POLICY);

  /* same QoS, plus one that doesn't matter to others */
  dds_reset_qos (qos);
  dds_qset_entity_name (qos, "wr1");
  dds_qset_transport_priority (qos, 7);
  dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
  const dds_entity_t wr = dds_create_writer (pp, tp, qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  dds_reset_qos (qos);
  rc = dds_get_qos (wr, qos);
  CU_ASSERT_EQ_FATAL (rc, 0);
  dds_durability_kind_t dur;
  dds_history_kind_t hist;
  CU_ASSERT (dds_qget_durability (qos, &dur) && dur == DDS_DURABILITY_TRANSIENT_LOCAL);
  CU_ASSERT (dds_qget_history (qos, &hist, NULL) && hist == DDS_HISTORY_KEEP_ALL);

  /* only once */
  e = dds_create_writer (pp, tp, NULL, NULL);
  CU_ASSERT_EQ (e, DDS_RETCODE_PRECONDITION_NOT_MET);

  /* no changes to the QoS, setting it to the current value is ok */
  rc = dds_set_qos (wr, qos);
  CU_ASSERT_EQ (rc, DDS_RETCODE_OK);
  dds_reset_qos (qos);
  dds_qset_transport_priority (qos, 8);
  rc = dds_set_qos (wr, qos);
  CU_ASSERT_EQ (rc, DDS_RETCODE_IMMUTABLE_POLICY);
  dds_reset_qos (qos);
  dds_qset_topicdata (qos, "x", 1);
  rc = dds_set_qos (tp, qos);
  CU_ASSERT_EQ (rc, DDS_RETCODE_IMMUTABLE_POLICY);
  dds_reset_qos (qos);
  dds_qset_groupdata (qos, "x", 1);
  rc = dds_set_qos (dds_get_publisher (wr), qos);
  CU_ASSERT_EQ (rc, DDS_RETCODE_IMMUTABLE_POLICY);
  dds_delete_qos (qos);

  /* built-in topics are not affected */
  e = dds_create_reader (pp, DDS_BUILTIN_TOPIC_DCPSPARTICIPANT, NULL, NULL);
  CU_ASSERT_GT (e, 0);

  rc = dds_delete (dom);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

CU_Test (ddsc_static_discovery, invalid_config)
{
  dds_entity_t dom;
  dom = create_domain (0, "file:///this/does/not/exist.xml", "");
  CU_ASSERT_LT (dom, 0);
  dom = create_domain (0, "<dds><nonsense/></dds>", "");
  CU_ASSERT_LT (dom, 0);
#ifdef DDS_HAS_NETWORK_PARTITIONS
  dom = create_domain (0, SYSDEF_A, "<Partitioning><NetworkPartitions><NetworkPartition name=\"p\" address=\"239.255.0.99\"/></NetworkPartitions></Partitioning>");
  CU_ASSERT_LT (dom, 0);
#endif
#ifdef DDSRT_HAVE_SSM
  dom = create_domain (0, SYSDEF_A, "<Discovery><DefaultMulticastAddress>232.1.2.3</DefaultMulticastAddress></Discovery>");
  CU_ASSERT_LT (dom, 0);
#endif
  /* failure must not leave anything behind */
  dom = create_domain (0, SYSDEF_A, "");
  CU_ASSERT_GT_FATAL (dom, 0);
  dds_return_t rc = dds_delete (dom);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

static char *make_large_sysdef (uint32_t nwriters)
{
  static const char head[] =
    "<dds><types><external_type_ref name=\"Space::Type1\"/></types>"
    "<domain_library name=\"d\"><domain name=\"zero\" domain_id=\"0\"/></domain_library>"
    "<application_library name=\"apps\"><application name=\"pubapp\"><domain_participant name=\"pp\" domain_ref=\"d::zero\">"
    "<register_type name=\"T1\" type_ref=\"Space::Type1\"/><topic name=\"keyed\" register_type_ref=\"T1\"/><publisher name=\"pub\">";
  static const char tail[] = "</publisher></domain_participant></application></application_library></dds>";
  const size_t size = sizeof (head) + sizeof (tail) + nwriters * (size_t) 60;
  char *str = ddsrt_malloc (size);
  size_t pos = (size_t) snprintf (str, size, "%s", head);
  for (uint32_t i = 0; i < nwriters; i++)
    pos += (size_t) snprintf (str + pos, size - pos, "<data_writer name=\"w%"PRIu32"\" topic_ref=\"keyed\"/>", i);
  (void) snprintf (str + pos, size - pos, "%s", tail);
  return str;
}

CU_Test (ddsc_static_discovery, message_size)
{
  /* The SPDP message can't be fragmented and has room for all endpoints in the definition */
  static const struct { uint32_t nwriters; const char *config; bool ok; } tests[] = {
    { 100,  "<General><MaxMessageSize>1400B</MaxMessageSize><FragmentSize>1300B</FragmentSize></General>", true },
    { 350,  "<General><MaxMessageSize>1400B</MaxMessageSize><FragmentSize>1300B</FragmentSize></General>", false },
    { 2048, "<General><MaxMessageSize>1400B</MaxMessageSize><FragmentSize>1300B</FragmentSize></General>", false },
    { 2048, "", true }
  };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    char *sysdef = make_large_sysdef (tests[i].nwriters);
    const dds_entity_t dom = create_domain (0, sysdef, tests[i].config);
    ddsrt_free (sysdef);
    CU_ASSERT_GT_FATAL (dom, 0);
    dds_qos_t *qos = dds_create_qos ();
    dds_qset_entity_name (qos, PUBAPP);
    const dds_entity_t pp = dds_create_participant (0, qos, NULL);
    dds_delete_qos (qos);
    tprintf ("%"PRIu32" writers, \"%s\": %"PRId32"\n", tests[i].nwriters, tests[i].config, pp);
    CU_ASSERT_EQ (pp > 0, tests[i].ok);
    /* those not in the definition don't include it in the SPDP message */
    (void) create_participant (0, NULL);
    const dds_return_t rc = dds_delete (dom);
    CU_ASSERT_EQ_FATAL (rc, 0);
  }
}

CU_Test (ddsc_static_discovery, digest_and_invalid_data)
{
  const dds_entity_t doma = create_domain (0, SYSDEF_A, "");
  const dds_entity_t doma1 = create_domain (1, SYSDEF_A, "");
  const dds_entity_t domb = create_domain (2, SYSDEF_B, "");
  CU_ASSERT_FATAL (doma > 0 && doma1 > 0 && domb > 0);
  /* get_domaingv needs an entity in the domain */
  struct ddsi_domaingv *gv = get_domaingv (create_participant (0, NULL));
  const struct ddsi_domaingv *gv1 = get_domaingv (create_participant (1, NULL));
  const struct ddsi_domaingv *gvb = get_domaingv (create_participant (2, NULL));
  CU_ASSERT_MEMEQ (gv->static_system->digest, sizeof (gv->static_system->digest), gv1->static_system->digest, sizeof (gv1->static_system->digest));
  CU_ASSERT_NEQ (memcmp (gv->static_system->digest, gvb->static_system->digest, sizeof (gv->static_system->digest)), 0);

  static const struct { bool ok; bool wrong_digest; uint32_t participant; uint32_t n; uint32_t eps[4]; } tests[] = {
    { true,  false, 0, 3, { 0, 0, 0 } },
    { true,  false, 1, 3, { 0x103, 0x202, 0 } },
    { false, true,  0, 3, { 0, 0, 0 } },
    { false, false, 2, 3, { 0, 0, 0 } },          /* participant out of range */
    { false, false, UINT32_MAX, 3, { 0, 0, 0 } },
    { false, false, 0, 2, { 0, 0 } },             /* wrong number of endpoints */
    { false, false, 0, 4, { 0, 0, 0, 0 } },
    { false, false, 0, 0, { 0 } },
    { false, false, 0, 3, { 0x3, 0, 0 } },        /* flags without an entity id */
    { false, false, 0, 3, { 0, 0x101, 0 } }       /* no data representation */
  };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    uint32_t eps[4];
    memcpy (eps, tests[i].eps, sizeof (eps));
    ddsi_plist_t plist;
    ddsi_plist_init_empty (&plist);
    plist.present = plist.aliased = PP_CYCLONE_STATIC_DISCOVERY;
    memcpy (plist.cyclone_static_discovery.digest, gv->static_system->digest, sizeof (gv->static_system->digest));
    if (tests[i].wrong_digest)
      plist.cyclone_static_discovery.digest[3] ^= 1;
    plist.cyclone_static_discovery.participant = tests[i].participant;
    plist.cyclone_static_discovery.endpoints.n = tests[i].n;
    plist.cyclone_static_discovery.endpoints.states = tests[i].n ? eps : NULL;
    const ddsi_guid_t guid = { .prefix = { .u = { 1, 2, 3 } }, .entityid = { .u = DDSI_ENTITYID_PARTICIPANT } };
    struct ddsi_static_proxypp_state *st = ddsi_static_proxypp_state_new (gv, &guid, &plist);
    tprintf ("case %d\n", (int) i);
    CU_ASSERT_EQ (st != NULL, tests[i].ok);
    ddsi_static_proxypp_state_free (st);
  }
  (void) dds_delete (doma);
  (void) dds_delete (doma1);
  (void) dds_delete (domb);
}
