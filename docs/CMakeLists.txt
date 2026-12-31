#
# Dannan - The Distributed Substrate
#
# Copyright (C) 2026 Tom Cully <mail@tomcully.com>
# Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
#
# The `docs` target: the API reference and the concept guides, by Doxygen, a build tool only
# (never a library dependency). Warnings are errors, so an undocumented public declaration in a
# header held to the gate fails the build. A header joins DANNAN_DOC_HEADERS once every public
# declaration in it is documented (the backfill's order is in TODO/ACTIVE.md); from 0.12.0 every
# header a release adds or changes is on it before the release is tagged.

find_package(Doxygen 1.9 REQUIRED)

set(DANNAN_DOC_HEADERS
  agree/admission.h
  agree/agreement.h
  agree/operations.h
  agree/registers.h
  agree/transaction.h
  agree/txn_step.h
  admin/administrators.h
  admin/administrators_routes.h
  admin/api.h
  admin/break_glass.h
  admin/cluster_administrators.h
  admin/common.h
  admin/dannan_routes.h
  admin/list_schema.h
  admin/lists.h
  admin/sign_on.h
  admin/tokens.h
  admin/user_store.h
  config/config.h
  config/environment.h
  config/node_settings.h
  context.h
  crypto/algorithm.h
  crypto/certificates.h
  crypto/openssl/adapters.h
  crypto/openssl/standard.h
  crypto/ports.h
  crypto/relaxation.h
  crypto/suite.h
  dns/resolver.h
  dns/wire.h
  encoding/case_fold.h
  encoding/zlib.h
  http/client.h
  http/fields.h
  http/caching.h
  http/compression.h
  http/conditional.h
  http/range.h
  http/forms.h
  http/representation.h
  http/requester.h
  http/server.h
  http/signed_url.h
  http/static_site.h
  http/upgrade.h
  contract/completion.h
  contract/hlc.h
  contract/names.h
  contract/step_gate.h
  contract/time_source.h
  contract/time_wait.h
  identity/clock_ceiling.h
  identity/password.h
  listen/backoff.h
  listen/rate_limiter.h
  node.h
  net/fanout.h
  net/peer_bound.h
  net/routes.h
  net/scheduler.h
  placement/placement.h
  ports.h
  sched/buffer_pool.h
  sched/retained_memory.h
  status/readiness.h
  storage/faulting_file_system.h
  storage/file_system.h
  supervise/command.h
  supervise/node_program.h
)
set(DANNAN_DOC_GUIDES
  guide/index.md
  guide/nodes.md
  guide/membership.md
  guide/founding.md
  guide/admission.md
  guide/transactions.md
  guide/clocks.md
  guide/delivery.md
  guide/faults.md
  guide/settings.md
  guide/admin.md
  guide/namespaces.dox
)

set(inputs)
foreach(header ${DANNAN_DOC_HEADERS})
  list(APPEND inputs "${PROJECT_SOURCE_DIR}/dannan/${header}")
endforeach()
foreach(guide ${DANNAN_DOC_GUIDES})
  list(APPEND inputs "${CMAKE_CURRENT_SOURCE_DIR}/${guide}")
endforeach()
list(JOIN inputs " " DANNAN_DOC_INPUT)
set(DANNAN_DOC_OUTPUT "${PROJECT_BINARY_DIR}/docs")
configure_file(Doxyfile.in "${PROJECT_BINARY_DIR}/Doxyfile" @ONLY)

add_custom_target(docs
  COMMAND ${DOXYGEN_EXECUTABLE} "${PROJECT_BINARY_DIR}/Doxyfile"
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  COMMENT "The API reference and guides, by Doxygen, warnings as errors"
  VERBATIM)
