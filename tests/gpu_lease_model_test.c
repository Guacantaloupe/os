#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../kernel/user/gpu_lease_model.h"

static int check(int condition, const char *name) {
    if (!condition) {
        fprintf(stderr, "FAILED: %s\n", name);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;

    os_gpu_lease_t lease;
    memset(&lease, 0, sizeof(lease));
    failures += check(os_gpu_lease_grant(&lease, 10U,
                                         OS_GPU_LEASE_RIGHT_SUBMIT |
                                             OS_GPU_LEASE_RIGHT_TRANSFER,
                                         5U) == OS_GPU_LEASE_OK,
                      "a valid lease is granted");
    failures += check(os_gpu_lease_validate(&lease, 10U, 5U,
                                            OS_GPU_LEASE_RIGHT_SUBMIT) ==
                          OS_GPU_LEASE_OK,
                      "the owner can submit within its rights and epoch");
    failures += check(os_gpu_lease_validate(&lease, 11U, 5U,
                                            OS_GPU_LEASE_RIGHT_SUBMIT) ==
                          OS_GPU_LEASE_FOREIGN,
                      "another process group is rejected as foreign");
    failures += check(os_gpu_lease_validate(&lease, 10U, 5U,
                                            OS_GPU_LEASE_RIGHT_SHARE) ==
                          OS_GPU_LEASE_DENIED,
                      "a right outside the lease is denied");
    failures += check(os_gpu_lease_validate(&lease, 10U, 6U,
                                            OS_GPU_LEASE_RIGHT_SUBMIT) ==
                          OS_GPU_LEASE_STALE,
                      "an old device epoch is stale");
    failures += check(os_gpu_lease_validate(&lease, 10U, 5U, 0U) ==
                          OS_GPU_LEASE_INVALID,
                      "a request with no required right is invalid");
    failures += check(os_gpu_lease_grant(&lease, 0U,
                                         OS_GPU_LEASE_RIGHT_SUBMIT, 5U) ==
                              OS_GPU_LEASE_INVALID &&
                          os_gpu_lease_grant(&lease, 10U, 0U, 5U) ==
                              OS_GPU_LEASE_INVALID &&
                          os_gpu_lease_grant(&lease, 10U,
                                             OS_GPU_LEASE_RIGHT_SUBMIT, 0U) ==
                              OS_GPU_LEASE_INVALID,
                      "invalid grants are rejected");

    failures += check(os_gpu_lease_revoke(&lease) == OS_GPU_LEASE_OK,
                      "a lease can be revoked");
    uint32_t revoked_generation = lease.generation;
    failures += check(os_gpu_lease_validate(&lease, 10U, 5U,
                                            OS_GPU_LEASE_RIGHT_SUBMIT) ==
                          OS_GPU_LEASE_REVOKED,
                      "a revoked lease is rejected");
    failures += check(os_gpu_lease_revoke(&lease) == OS_GPU_LEASE_OK &&
                          lease.generation != revoked_generation,
                      "revocation advances the lease generation");

    os_gpu_lease_t reset_leases[2];
    memset(reset_leases, 0, sizeof(reset_leases));
    failures += check(os_gpu_lease_grant(&reset_leases[0], 1U,
                                         OS_GPU_LEASE_RIGHT_SUBMIT, 9U) ==
                              OS_GPU_LEASE_OK &&
                          os_gpu_lease_grant(&reset_leases[1], 2U,
                                             OS_GPU_LEASE_RIGHT_SUBMIT, 9U) ==
                              OS_GPU_LEASE_OK,
                      "two leases exist before reset");
    os_gpu_leases_reset(reset_leases, 2U);
    failures += check(reset_leases[0].revoked && reset_leases[1].revoked &&
                          os_gpu_lease_validate(&reset_leases[0], 1U, 9U,
                                                OS_GPU_LEASE_RIGHT_SUBMIT) ==
                              OS_GPU_LEASE_REVOKED,
                      "a device reset revokes every lease");

    os_gpu_object_table_t table;
    os_gpu_object_table_init(&table, 2U);
    uint32_t context_handle = 0U, context_generation = 0U;
    uint32_t resource_handle = 0U, resource_generation = 0U;
    failures += check(os_gpu_object_create(
                          &table, 10U, OS_GPU_OBJECT_KIND_CONTEXT, 1U, 1U,
                          &context_handle, &context_generation) ==
                          OS_GPU_LEASE_OK &&
                          context_handle == 1U && context_generation == 1U,
                      "the first context is created with handle and generation");
    failures += check(os_gpu_object_create(
                          &table, 20U, OS_GPU_OBJECT_KIND_RESOURCE, 1U, 1U,
                          &resource_handle, &resource_generation) ==
                          OS_GPU_LEASE_OK &&
                          resource_handle == 2U && resource_generation == 1U,
                      "another process group gets its own resource");
    failures += check(os_gpu_object_validate(&table, 10U, context_handle,
                                             context_generation, 1U) ==
                          OS_GPU_LEASE_OK,
                      "the owner validates its context");
    failures += check(os_gpu_object_validate(&table, 11U, context_handle,
                                             context_generation, 1U) ==
                          OS_GPU_LEASE_FOREIGN,
                      "a foreign process group cannot use the context");
    failures += check(os_gpu_object_validate(&table, 10U, context_handle,
                                             context_generation + 1U, 1U) ==
                          OS_GPU_LEASE_STALE,
                      "a stale object generation is rejected");
    failures += check(os_gpu_object_validate(&table, 10U, context_handle,
                                             context_generation, 2U) ==
                          OS_GPU_LEASE_STALE,
                      "an object from an old device epoch is stale");

    uint32_t context_handle2 = 0U, context_generation2 = 0U;
    failures += check(os_gpu_object_create(
                          &table, 10U, OS_GPU_OBJECT_KIND_CONTEXT, 1U, 1U,
                          &context_handle2, &context_generation2) ==
                          OS_GPU_LEASE_LIMIT,
                      "the object quota is enforced");
    failures += check(os_gpu_object_release(&table, 10U, resource_handle,
                                            resource_generation) ==
                          OS_GPU_LEASE_FOREIGN &&
                          os_gpu_object_validate(&table, 20U, resource_handle,
                                                 resource_generation, 1U) ==
                              OS_GPU_LEASE_OK,
                      "another owner cannot release a live resource");
    failures += check(os_gpu_object_release(&table, 10U, context_handle,
                                            context_generation) ==
                          OS_GPU_LEASE_OK &&
                          os_gpu_object_validate(&table, 10U, context_handle,
                                                 context_generation, 1U) ==
                              OS_GPU_LEASE_NOT_FOUND,
                      "release removes the object");
    uint32_t reused_handle = 0U, reused_generation = 0U;
    failures += check(os_gpu_object_create(
                          &table, 10U, OS_GPU_OBJECT_KIND_CONTEXT, 1U, 1U,
                          &reused_handle, &reused_generation) ==
                          OS_GPU_LEASE_OK &&
                          reused_handle == context_handle &&
                          reused_generation != context_generation,
                      "a reused slot gets a new generation");
    failures += check(os_gpu_object_validate(&table, 10U, context_handle,
                                             context_generation, 1U) ==
                          OS_GPU_LEASE_STALE,
                      "the old generation cannot alias the reused slot");

    failures += check(os_gpu_object_session_close(&table, 10U) == 1U,
                      "session close releases only the caller's objects");
    failures += check(os_gpu_object_validate(&table, 20U, resource_handle,
                                             resource_generation, 1U) ==
                          OS_GPU_LEASE_OK,
                      "another process group's resource survives session close");
    failures += check(table.used == 1U, "the table accounting follows closure");

    failures += check(os_gpu_object_table_reset(&table) == 1U &&
                          table.used == 0U &&
                          os_gpu_object_validate(&table, 20U, resource_handle,
                                                 resource_generation, 1U) ==
                              OS_GPU_LEASE_NOT_FOUND,
                      "a reset invalidates the remaining objects");
    failures += check(os_gpu_object_create(&table, 0U, 1U, 1U, 1U, &context_handle,
                                           &context_generation) ==
                              OS_GPU_LEASE_INVALID &&
                          os_gpu_object_validate(&table, 10U, 0U, 1U, 1U) ==
                              OS_GPU_LEASE_INVALID,
                      "invalid object arguments are rejected");

    if (failures) {
        fprintf(stderr, "GPU lease model: %d check(s) FAILED\n", failures);
        return 1;
    }
    puts("GPU lease model PASS");
    return 0;
}
