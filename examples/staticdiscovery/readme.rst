..
   Copyright(c) 2026 ZettaScale Technology and others

   This program and the accompanying materials are made available under the
   terms of the Eclipse Public License v. 2.0 which is available at
   http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
   v. 1.0 which is available at
   http://www.eclipse.org/org/documents/edl-v10.php.

   SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

.. index::
   single: Examples; Static discovery
   single: Static discovery example

.. _staticdiscovery_bm:

Static discovery
================

This is the HelloWorld example using :ref:`static_discovery`: the reader and the writer are described
in a file, instead of being discovered.

Design
******

The example consists of:

- **StaticDiscoveryPublisher**: implements the publisher's main
- **StaticDiscoverySubscriber**: implements the subscriber's main
- ``system.xml``: the system definition with both applications
- ``cyclonedds.xml``: the configuration that refers to ``system.xml``

There are two differences with the source code of the HelloWorld example: the participants have a name
that links them to the system definition, and the QoS is not set because it is in the system definition.

Running the example
*******************

The path of the system definition in ``cyclonedds.xml`` is a relative one, so run the applications in
the directory with the XML files, each in its own terminal, with the configuration set to the file:

| **Windows:** ``set CYCLONEDDS_URI=file://cyclonedds.xml``
| **Linux:** ``export CYCLONEDDS_URI=file://cyclonedds.xml``

Then start ``StaticDiscoverySubscriber`` in the first and ``StaticDiscoveryPublisher`` in the second.
