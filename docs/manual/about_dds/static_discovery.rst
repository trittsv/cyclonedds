..
   Copyright(c) 2026 ZettaScale Technology and others

   This program and the accompanying materials are made available under the
   terms of the Eclipse Public License v. 2.0 which is available at
   http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
   v. 1.0 which is available at
   http://www.eclipse.org/org/documents/edl-v10.php.

   SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

.. include:: ../external-links.part.rst
.. index::
   ! Static discovery
   single: Discovery; Static

.. _static_discovery:

Static discovery
################

Normally, |var-project| discovers the readers and writers in a system by
exchanging a description of each one of them between all participants (see
:ref:`discovery_participants_endpoints`). If the applications in the system are
known in advance, they can instead be described in a *system definition* file
that is available on all nodes. This reduces the amount of discovery data and
guarantees that the readers and writers are what the system designer intended.

What changes is the discovery of readers and writers. Participants still
discover each other using SPDP, so addresses don't need to be configured, nodes
can be started in any order and the loss of a node is still detected. The SPDP
message additionally states which of the readers and writers in the system
definition currently exist.

Enabling static discovery
=========================

Set ``Discovery/SystemDefinition`` in the configuration to the location of the
file:

.. code-block:: xml

    <CycloneDDS>
      <Domain Id="any">
        <Discovery>
          <SystemDefinition>file:///etc/system.xml</SystemDefinition>
        </Discovery>
      </Domain>
    </CycloneDDS>

An error in the file, or a configuration that cannot be combined with static
discovery, causes creating the domain (and hence the participant) to fail. The
details are in the log.

System definition
=================

The file uses the syntax of |url::omg_xml_1.0|, the same as that used for the
:ref:`qos_provider`. A single file can be used for both. These are the parts
that matter for static discovery:

- ``<types>`` lists the names of the types;
- ``<qos_library>`` contains QoS profiles;
- ``<domain_library>`` contains the domains, optionally with topics;
- ``<domain_participant_library>`` contains participants from which others can
  inherit;
- ``<application_library>`` contains the applications with their participants,
  readers and writers.

For example:

.. literalinclude:: ../../../examples/staticdiscovery/system.xml
    :language: xml

An element can only refer to elements that precede it in the file. Only the
participants in the application libraries that are in the domain in question
are used. The domain id is compared with ``Discovery/ExternalDomainId``, which
by default is equal to the domain id used by the application.

The QoS of a reader or writer is the combination of, in order of precedence:

#. its own QoS, including the profile it refers to;
#. the partition, presentation and group data of the publisher or subscriber;
#. the QoS of the topic;
#. the defaults.

.. note::

    If a profile contains, for example, a ``<datawriter_qos>``, then that one is
    used and the ``<datawriter_qos>`` in the profile it is based on is ignored.
    The base profile is only used for those kinds of QoS that are not in the
    profile itself. This is the same as for the QoS provider.

Linking the application
=======================

The application creates its participant, topics, readers and writers as usual.

A participant is the one in the system definition if its entity name is
``application library::application::participant``:

.. code-block:: C

    dds_qos_t *qos = dds_create_qos ();
    dds_qset_entity_name (qos, "HelloWorldApps::publisher::participant");
    dds_entity_t participant = dds_create_participant (DDS_DOMAIN_DEFAULT, qos, NULL);
    dds_delete_qos (qos);

All other participants use dynamic discovery, also when static discovery is
enabled.

A reader or writer in such a participant is matched with the system definition
using the topic name. If there are several for the same topic, its entity name
must be set to that of the reader or writer in the system definition, for
example ``writer`` or ``publisher::writer``. Creating it fails with:

- ``DDS_RETCODE_PRECONDITION_NOT_MET`` if it is not in the system definition, if
  it is ambiguous, if the type name is different or if it already exists;
- ``DDS_RETCODE_INCONSISTENT_POLICY`` if the application sets a QoS that
  contradicts the system definition.

QoS settings that the application doesn't set are taken from the system
definition, so there is generally no need for the application to set any.
Changing the QoS of a topic, publisher, subscriber, reader or writer in such a
participant is not possible: ``dds_set_qos`` returns
``DDS_RETCODE_IMMUTABLE_POLICY``.

Not all readers and writers in the system definition need to exist, and they can
be deleted and created again.

Combining static and dynamic discovery
======================================

Static discovery is used between a pair of participants if both are in the
system definition and both have loaded the same one. A digest in the SPDP
message is used for checking the latter. The digest covers the contents, so
comments and layout don't matter, but the order of the applications,
participants, readers and writers does. If the digest is different, a warning is
logged and dynamic discovery is used for this pair.

Dynamic discovery is also used if either is not in a system definition, for
example with tools and with other DDS implementations. Such a pair also exchanges
type information, and uses it for matching in the usual way.

Limitations
===========

- |var-project-short| must have been built with support for the QoS provider
  (``ENABLE_QOS_PROVIDER``, which is the default).
- DDS Security, network partitions, source-specific multicast and PSMX plugins
  are not supported in combination with static discovery.
- Between statically defined participants the types are checked by name only: no
  type information is exchanged. Forcing type validation is therefore not
  supported.
- A participant can have at most 2048 readers and writers in the system
  definition. The SPDP message contains 4 bytes for each of these, whether or
  not they currently exist, and it cannot be fragmented by DDSI. Creating the
  participant fails if the message would exceed ``General/MaxMessageSize``. That
  is by default larger than the MTU of most networks: reduce it if the network
  does not support IP fragmentation. At 1400 bytes, there is room for roughly
  200 readers and writers.
