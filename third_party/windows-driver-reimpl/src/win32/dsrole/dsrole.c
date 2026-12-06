/*
 * dsrole.c - the whole export structure, read from the PE export directory.
 *
 * Every named row is either a FORWARDER (the export RVA lands inside the export section, so it is a
 * "DLL.Function" string) or LOCAL CODE in this image. Slots that carry no name are ORDINAL-ONLY and are
 * verified by ordinal range instead, which is why the slot count below can exceed the named count.
 *
 * exports 2, forwarders 0, EAT slots 2, ordinal-only 0
 */

typedef struct _DSROLE_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} DSROLE_EXPORT;

const char* const g_DSROLE_ModuleName = "dsrole.dll";
const int g_DSROLE_NamedCount = 2;
const int g_DSROLE_SlotCount = 2;

const DSROLE_EXPORT g_DSROLE_Exports[] = {
    { "DsRoleFreeMemory", 0 },
    { "DsRoleGetPrimaryDomainInformation", 0 },
};

const int g_DSROLE_ExportCount = 2;

/* ================================================================== */
/* dsrole.dll - measured contract of DsRoleGetPrimaryDomainInformation. */
/*                                                                     */
/* MEASURED (ServerName = NULL, i.e. the local machine):                */
/*   level 0 -> 87 (ERROR_INVALID_PARAMETER), *Buffer = NULL            */
/*   level 1 -> 0, DsRolePrimaryDomainInfoBasic, MachineRole = 0        */
/*              (DsRole_RoleStandaloneWorkstation), Flags = 0,          */
/*              DomainNameFlat = "WORKGROUP", Dns/Forest = NULL         */
/*   level 2 -> 0, DsRoleUpgradeStatus, all zero                        */
/*   level 3 -> 0, DsRoleOperationState, all zero                       */
/*   level 4 -> 87, *Buffer = NULL                                      */
/*   every call sets LastError to 997 (ERROR_IO_PENDING)                */
/*                                                                     */
/* GAP: the domain name is machine-specific ("WORKGROUP" on this box,    */
/* a domain name on a joined machine), so the model validates the LEVEL  */
/* contract and the result INVARIANTS rather than hard-coding a name.    */
/* ================================================================== */

unsigned long
DsRoleValidateLevel(unsigned long Level)
{
    if (Level == 1ul || Level == 2ul || Level == 3ul) {
        return 0ul;
    }
    return 87ul;      /* MEASURED: both 0 and 4 are rejected */
}

/* The invariants the basic level must satisfy on any machine. */
int
DsRoleBasicInvariant(long MachineRole, int FlatIsNotNull)
{
    if (MachineRole < 0 || MachineRole > 5) {
        return 0;     /* DsRole_RoleStandaloneWorkstation .. PrimaryDomainController */
    }
    if (!FlatIsNotNull) {
        return 0;     /* the flat name is always present */
    }
    return 1;
}
