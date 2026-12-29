// Copyright(c) 2026 ZettaScale Technology and others
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__SYSDEF_STATIC_H
#define DDS__SYSDEF_STATIC_H

#include "dds/export.h"
#include "dds/ddsrt/retcode.h"
#include "dds/ddsi/ddsi_static_discovery.h"

#if defined (__cplusplus)
extern "C" {
#endif

struct dds_sysdef_system;

/**
 * @brief Extract the participants and endpoints of all applications in a domain
 * @component dds_sysdef_api
 *
 * This resolves all references and inheritance, participants are named
 * "application library::application::participant".
 *
 * @param[in] sysdef     system definition, all libraries must have been parsed
 * @param[in] domain_id  domain id, participants in other domains are skipped
 * @param[out] sys       on success, a newly allocated object to be freed using ddsi_static_system_free
 *
 * @return a DDS return code
 */
DDS_EXPORT_INTERNAL_FUNCTION dds_return_t dds_sysdef_get_static_system (const struct dds_sysdef_system *sysdef, uint32_t domain_id, struct ddsi_static_system **sys);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__SYSDEF_STATIC_H */
