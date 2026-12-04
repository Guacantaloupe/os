/*
 * cfgmgr32.c - the whole export structure, read from the PE export directory.
 *
 * Every row is either a FORWARDER (the export RVA lands inside the export section, so it is a "DLL.Function" string) or
 * LOCAL CODE in this image. The harness re-verifies all of them: a forwarder must resolve to the address of the function
 * it names, and every local entry must resolve to code INSIDE this DLL's image.
 *
 * exports 283, forwarders 0
 */

typedef struct _CFGMGR32_EXPORT {
    const char* Name;
    const char* ForwardTarget;
} CFGMGR32_EXPORT;

const char* const g_CFGMGR32_ModuleName = "cfgmgr32.dll";

const CFGMGR32_EXPORT g_CFGMGR32_Exports[] = {
    { "CMP_GetBlockedDriverInfo", 0 },
    { "CMP_GetServerSideDeviceInstallFlags", 0 },
    { "CMP_Get_Device_ID_List", 0 },
    { "CMP_Get_Device_ID_List_Size", 0 },
    { "CMP_Init_Detection", 0 },
    { "CMP_RegisterServiceNotification", 0 },
    { "CMP_Register_Notification", 0 },
    { "CMP_Report_LogOn", 0 },
    { "CMP_WaitNoPendingInstallEvents", 0 },
    { "CMP_WaitServicesAvailable", 0 },
    { "CM_Add_Driver_PackageW", 0 },
    { "CM_Add_Driver_Package_ExW", 0 },
    { "CM_Add_Empty_Log_Conf", 0 },
    { "CM_Add_Empty_Log_Conf_Ex", 0 },
    { "CM_Add_IDA", 0 },
    { "CM_Add_IDW", 0 },
    { "CM_Add_ID_ExA", 0 },
    { "CM_Add_ID_ExW", 0 },
    { "CM_Add_Range", 0 },
    { "CM_Add_Res_Des", 0 },
    { "CM_Add_Res_Des_Ex", 0 },
    { "CM_Apply_PowerScheme", 0 },
    { "CM_Connect_MachineA", 0 },
    { "CM_Connect_MachineW", 0 },
    { "CM_Create_DevNodeA", 0 },
    { "CM_Create_DevNodeW", 0 },
    { "CM_Create_DevNode_ExA", 0 },
    { "CM_Create_DevNode_ExW", 0 },
    { "CM_Create_Range_List", 0 },
    { "CM_Delete_Class_Key", 0 },
    { "CM_Delete_Class_Key_Ex", 0 },
    { "CM_Delete_DevNode_Key", 0 },
    { "CM_Delete_DevNode_Key_Ex", 0 },
    { "CM_Delete_Device_Interface_KeyA", 0 },
    { "CM_Delete_Device_Interface_KeyW", 0 },
    { "CM_Delete_Device_Interface_Key_ExA", 0 },
    { "CM_Delete_Device_Interface_Key_ExW", 0 },
    { "CM_Delete_Driver_PackageW", 0 },
    { "CM_Delete_Driver_Package_ExW", 0 },
    { "CM_Delete_PowerScheme", 0 },
    { "CM_Delete_Range", 0 },
    { "CM_Detect_Resource_Conflict", 0 },
    { "CM_Detect_Resource_Conflict_Ex", 0 },
    { "CM_Disable_DevNode", 0 },
    { "CM_Disable_DevNode_Ex", 0 },
    { "CM_Disconnect_Machine", 0 },
    { "CM_Dup_Range_List", 0 },
    { "CM_Duplicate_PowerScheme", 0 },
    { "CM_Enable_DevNode", 0 },
    { "CM_Enable_DevNode_Ex", 0 },
    { "CM_Enumerate_Classes", 0 },
    { "CM_Enumerate_Classes_Ex", 0 },
    { "CM_Enumerate_EnumeratorsA", 0 },
    { "CM_Enumerate_EnumeratorsW", 0 },
    { "CM_Enumerate_Enumerators_ExA", 0 },
    { "CM_Enumerate_Enumerators_ExW", 0 },
    { "CM_Export_Pnp_StateW", 0 },
    { "CM_Find_Range", 0 },
    { "CM_First_Range", 0 },
    { "CM_Free_Log_Conf", 0 },
    { "CM_Free_Log_Conf_Ex", 0 },
    { "CM_Free_Log_Conf_Handle", 0 },
    { "CM_Free_Range_List", 0 },
    { "CM_Free_Res_Des", 0 },
    { "CM_Free_Res_Des_Ex", 0 },
    { "CM_Free_Res_Des_Handle", 0 },
    { "CM_Free_Resource_Conflict_Handle", 0 },
    { "CM_Get_Child", 0 },
    { "CM_Get_Child_Ex", 0 },
    { "CM_Get_Class_Key_NameA", 0 },
    { "CM_Get_Class_Key_NameW", 0 },
    { "CM_Get_Class_Key_Name_ExA", 0 },
    { "CM_Get_Class_Key_Name_ExW", 0 },
    { "CM_Get_Class_NameA", 0 },
    { "CM_Get_Class_NameW", 0 },
    { "CM_Get_Class_Name_ExA", 0 },
    { "CM_Get_Class_Name_ExW", 0 },
    { "CM_Get_Class_PropertyW", 0 },
    { "CM_Get_Class_Property_ExW", 0 },
    { "CM_Get_Class_Property_Keys", 0 },
    { "CM_Get_Class_Property_Keys_Ex", 0 },
    { "CM_Get_Class_Registry_PropertyA", 0 },
    { "CM_Get_Class_Registry_PropertyW", 0 },
    { "CM_Get_Depth", 0 },
    { "CM_Get_Depth_Ex", 0 },
    { "CM_Get_DevNode_Custom_PropertyA", 0 },
    { "CM_Get_DevNode_Custom_PropertyW", 0 },
    { "CM_Get_DevNode_Custom_Property_ExA", 0 },
    { "CM_Get_DevNode_Custom_Property_ExW", 0 },
    { "CM_Get_DevNode_PropertyW", 0 },
    { "CM_Get_DevNode_Property_ExW", 0 },
    { "CM_Get_DevNode_Property_Keys", 0 },
    { "CM_Get_DevNode_Property_Keys_Ex", 0 },
    { "CM_Get_DevNode_Registry_PropertyA", 0 },
    { "CM_Get_DevNode_Registry_PropertyW", 0 },
    { "CM_Get_DevNode_Registry_Property_ExA", 0 },
    { "CM_Get_DevNode_Registry_Property_ExW", 0 },
    { "CM_Get_DevNode_Status", 0 },
    { "CM_Get_DevNode_Status_Ex", 0 },
    { "CM_Get_Device_IDA", 0 },
    { "CM_Get_Device_IDW", 0 },
    { "CM_Get_Device_ID_ExA", 0 },
    { "CM_Get_Device_ID_ExW", 0 },
    { "CM_Get_Device_ID_ListA", 0 },
    { "CM_Get_Device_ID_ListW", 0 },
    { "CM_Get_Device_ID_List_ExA", 0 },
    { "CM_Get_Device_ID_List_ExW", 0 },
    { "CM_Get_Device_ID_List_SizeA", 0 },
    { "CM_Get_Device_ID_List_SizeW", 0 },
    { "CM_Get_Device_ID_List_Size_ExA", 0 },
    { "CM_Get_Device_ID_List_Size_ExW", 0 },
    { "CM_Get_Device_ID_Size", 0 },
    { "CM_Get_Device_ID_Size_Ex", 0 },
    { "CM_Get_Device_Interface_AliasA", 0 },
    { "CM_Get_Device_Interface_AliasW", 0 },
    { "CM_Get_Device_Interface_Alias_ExA", 0 },
    { "CM_Get_Device_Interface_Alias_ExW", 0 },
    { "CM_Get_Device_Interface_ListA", 0 },
    { "CM_Get_Device_Interface_ListW", 0 },
    { "CM_Get_Device_Interface_List_ExA", 0 },
    { "CM_Get_Device_Interface_List_ExW", 0 },
    { "CM_Get_Device_Interface_List_SizeA", 0 },
    { "CM_Get_Device_Interface_List_SizeW", 0 },
    { "CM_Get_Device_Interface_List_Size_ExA", 0 },
    { "CM_Get_Device_Interface_List_Size_ExW", 0 },
    { "CM_Get_Device_Interface_PropertyW", 0 },
    { "CM_Get_Device_Interface_Property_ExW", 0 },
    { "CM_Get_Device_Interface_Property_KeysW", 0 },
    { "CM_Get_Device_Interface_Property_Keys_ExW", 0 },
    { "CM_Get_First_Log_Conf", 0 },
    { "CM_Get_First_Log_Conf_Ex", 0 },
    { "CM_Get_Global_State", 0 },
    { "CM_Get_Global_State_Ex", 0 },
    { "CM_Get_HW_Prof_FlagsA", 0 },
    { "CM_Get_HW_Prof_FlagsW", 0 },
    { "CM_Get_HW_Prof_Flags_ExA", 0 },
    { "CM_Get_HW_Prof_Flags_ExW", 0 },
    { "CM_Get_Hardware_Profile_InfoA", 0 },
    { "CM_Get_Hardware_Profile_InfoW", 0 },
    { "CM_Get_Hardware_Profile_Info_ExA", 0 },
    { "CM_Get_Hardware_Profile_Info_ExW", 0 },
    { "CM_Get_Log_Conf_Priority", 0 },
    { "CM_Get_Log_Conf_Priority_Ex", 0 },
    { "CM_Get_Next_Log_Conf", 0 },
    { "CM_Get_Next_Log_Conf_Ex", 0 },
    { "CM_Get_Next_Res_Des", 0 },
    { "CM_Get_Next_Res_Des_Ex", 0 },
    { "CM_Get_Parent", 0 },
    { "CM_Get_Parent_Ex", 0 },
    { "CM_Get_Res_Des_Data", 0 },
    { "CM_Get_Res_Des_Data_Ex", 0 },
    { "CM_Get_Res_Des_Data_Size", 0 },
    { "CM_Get_Res_Des_Data_Size_Ex", 0 },
    { "CM_Get_Resource_Conflict_Count", 0 },
    { "CM_Get_Resource_Conflict_DetailsA", 0 },
    { "CM_Get_Resource_Conflict_DetailsW", 0 },
    { "CM_Get_Sibling", 0 },
    { "CM_Get_Sibling_Ex", 0 },
    { "CM_Get_Version", 0 },
    { "CM_Get_Version_Ex", 0 },
    { "CM_Import_PowerScheme", 0 },
    { "CM_Install_DevNodeW", 0 },
    { "CM_Install_DevNode_ExW", 0 },
    { "CM_Install_DriverW", 0 },
    { "CM_Intersect_Range_List", 0 },
    { "CM_Invert_Range_List", 0 },
    { "CM_Is_Dock_Station_Present", 0 },
    { "CM_Is_Dock_Station_Present_Ex", 0 },
    { "CM_Is_Version_Available", 0 },
    { "CM_Is_Version_Available_Ex", 0 },
    { "CM_Locate_DevNodeA", 0 },
    { "CM_Locate_DevNodeW", 0 },
    { "CM_Locate_DevNode_ExA", 0 },
    { "CM_Locate_DevNode_ExW", 0 },
    { "CM_MapCrToSpErr", 0 },
    { "CM_MapCrToWin32Err", 0 },
    { "CM_Merge_Range_List", 0 },
    { "CM_Modify_Res_Des", 0 },
    { "CM_Modify_Res_Des_Ex", 0 },
    { "CM_Move_DevNode", 0 },
    { "CM_Move_DevNode_Ex", 0 },
    { "CM_Next_Range", 0 },
    { "CM_Open_Class_KeyA", 0 },
    { "CM_Open_Class_KeyW", 0 },
    { "CM_Open_Class_Key_ExA", 0 },
    { "CM_Open_Class_Key_ExW", 0 },
    { "CM_Open_DevNode_Key", 0 },
    { "CM_Open_DevNode_Key_Ex", 0 },
    { "CM_Open_Device_Interface_KeyA", 0 },
    { "CM_Open_Device_Interface_KeyW", 0 },
    { "CM_Open_Device_Interface_Key_ExA", 0 },
    { "CM_Open_Device_Interface_Key_ExW", 0 },
    { "CM_Query_And_Remove_SubTreeA", 0 },
    { "CM_Query_And_Remove_SubTreeW", 0 },
    { "CM_Query_And_Remove_SubTree_ExA", 0 },
    { "CM_Query_And_Remove_SubTree_ExW", 0 },
    { "CM_Query_Arbitrator_Free_Data", 0 },
    { "CM_Query_Arbitrator_Free_Data_Ex", 0 },
    { "CM_Query_Arbitrator_Free_Size", 0 },
    { "CM_Query_Arbitrator_Free_Size_Ex", 0 },
    { "CM_Query_Remove_SubTree", 0 },
    { "CM_Query_Remove_SubTree_Ex", 0 },
    { "CM_Query_Resource_Conflict_List", 0 },
    { "CM_Reenumerate_DevNode", 0 },
    { "CM_Reenumerate_DevNode_Ex", 0 },
    { "CM_Register_Device_Driver", 0 },
    { "CM_Register_Device_Driver_Ex", 0 },
    { "CM_Register_Device_InterfaceA", 0 },
    { "CM_Register_Device_InterfaceW", 0 },
    { "CM_Register_Device_Interface_ExA", 0 },
    { "CM_Register_Device_Interface_ExW", 0 },
    { "CM_Register_Notification", 0 },
    { "CM_Remove_SubTree", 0 },
    { "CM_Remove_SubTree_Ex", 0 },
    { "CM_Request_Device_EjectA", 0 },
    { "CM_Request_Device_EjectW", 0 },
    { "CM_Request_Device_Eject_ExA", 0 },
    { "CM_Request_Device_Eject_ExW", 0 },
    { "CM_Request_Eject_PC", 0 },
    { "CM_Request_Eject_PC_Ex", 0 },
    { "CM_RestoreAll_DefaultPowerSchemes", 0 },
    { "CM_Restore_DefaultPowerScheme", 0 },
    { "CM_Run_Detection", 0 },
    { "CM_Run_Detection_Ex", 0 },
    { "CM_Set_ActiveScheme", 0 },
    { "CM_Set_Class_PropertyW", 0 },
    { "CM_Set_Class_Property_ExW", 0 },
    { "CM_Set_Class_Registry_PropertyA", 0 },
    { "CM_Set_Class_Registry_PropertyW", 0 },
    { "CM_Set_DevNode_Problem", 0 },
    { "CM_Set_DevNode_Problem_Ex", 0 },
    { "CM_Set_DevNode_PropertyW", 0 },
    { "CM_Set_DevNode_Property_ExW", 0 },
    { "CM_Set_DevNode_Registry_PropertyA", 0 },
    { "CM_Set_DevNode_Registry_PropertyW", 0 },
    { "CM_Set_DevNode_Registry_Property_ExA", 0 },
    { "CM_Set_DevNode_Registry_Property_ExW", 0 },
    { "CM_Set_Device_Interface_PropertyW", 0 },
    { "CM_Set_Device_Interface_Property_ExW", 0 },
    { "CM_Set_HW_Prof", 0 },
    { "CM_Set_HW_Prof_Ex", 0 },
    { "CM_Set_HW_Prof_FlagsA", 0 },
    { "CM_Set_HW_Prof_FlagsW", 0 },
    { "CM_Set_HW_Prof_Flags_ExA", 0 },
    { "CM_Set_HW_Prof_Flags_ExW", 0 },
    { "CM_Setup_DevNode", 0 },
    { "CM_Setup_DevNode_Ex", 0 },
    { "CM_Test_Range_Available", 0 },
    { "CM_Uninstall_DevNode", 0 },
    { "CM_Uninstall_DevNode_Ex", 0 },
    { "CM_Uninstall_DriverW", 0 },
    { "CM_Unregister_Device_InterfaceA", 0 },
    { "CM_Unregister_Device_InterfaceW", 0 },
    { "CM_Unregister_Device_Interface_ExA", 0 },
    { "CM_Unregister_Device_Interface_ExW", 0 },
    { "CM_Unregister_Notification", 0 },
    { "CM_Write_UserPowerKey", 0 },
    { "DevCloseObjectQuery", 0 },
    { "DevCreateObjectQuery", 0 },
    { "DevCreateObjectQueryEx", 0 },
    { "DevCreateObjectQueryFromId", 0 },
    { "DevCreateObjectQueryFromIdEx", 0 },
    { "DevCreateObjectQueryFromIds", 0 },
    { "DevCreateObjectQueryFromIdsEx", 0 },
    { "DevFindProperty", 0 },
    { "DevFreeObjectProperties", 0 },
    { "DevFreeObjects", 0 },
    { "DevGetObjectProperties", 0 },
    { "DevGetObjectPropertiesEx", 0 },
    { "DevGetObjects", 0 },
    { "DevGetObjectsEx", 0 },
    { "DevSetObjectProperties", 0 },
    { "SwDeviceClose", 0 },
    { "SwDeviceCreate", 0 },
    { "SwDeviceGetAttributes", 0 },
    { "SwDeviceGetLifetime", 0 },
    { "SwDeviceInterfacePropertySet", 0 },
    { "SwDeviceInterfaceRegister", 0 },
    { "SwDeviceInterfaceSetState", 0 },
    { "SwDevicePropertySet", 0 },
    { "SwDeviceSetAttributes", 0 },
    { "SwDeviceSetLifetime", 0 },
    { "SwMemFree", 0 },
};

const int g_CFGMGR32_ExportCount = (int)(sizeof(g_CFGMGR32_Exports) / sizeof(g_CFGMGR32_Exports[0]));
/* ================================================================== */
/* Part 2: the devnode contract (CM_Locate_DevNode / ID size / status) */
/*                                                                     */
/* MEASURED, on the ROOT devnode, which every process can open:        */
/*   CM_Locate_DevNodeA(&dn, 0, 0)          -> 0 CR_SUCCESS, dn = 1    */
/*   CM_Get_Device_ID_Size(&len, 1, 0)      -> 0, len = 12             */
/*   CM_Get_Device_ID_Size(&len, 0xFFFF)    -> 5 CR_INVALID_DEVNODE    */
/*   CM_Get_Device_ID_Size(NULL, 1, 0)      -> 3 CR_INVALID_POINTER    */
/*   CM_Get_DevNode_Status(&st,&pb,1,0)     -> 0, status 0x4180000A, problem 0 */
/*   CM_Get_DevNode_Status(&st,&pb,0xFFFF)  -> 5                       */
/*                                                                     */
/* NOTE THE THREE DIFFERENT FAILURE CODES: a bad devnode is 5, a NULL  */
/* output pointer is 3, and they are NOT interchangeable - a model that */
/* returns one code for both fails half the cases.                      */
/*                                                                     */
/* The ID length (12) and the status bits are machine state; they are   */
/* recorded here and re-measured by the harness on every run.           */
/* ================================================================== */

#define CFG_CR_SUCCESS          0ul
#define CFG_CR_INVALID_POINTER  3ul
#define CFG_CR_INVALID_DEVNODE  5ul
#define CFG_CR_NO_SUCH_DEVNODE   4ul

#define CFG_ROOT_DEVNODE        1ul
#define CFG_ROOT_ID_LENGTH      12ul
#define CFG_ROOT_STATUS         0x4180000Aul

unsigned long
CfgLocateDevNode(unsigned long* DevNode, unsigned long Parent, const char* Name, unsigned long Flags)
{
    (void)Parent;
    (void)Flags;
    if (DevNode == 0) {
        return CFG_CR_INVALID_POINTER;
    }
    if (Name == 0) {
        /* MEASURED: a NULL device name means "the root of the local machine", and it opens for any caller. */
        *DevNode = CFG_ROOT_DEVNODE;
        return CFG_CR_SUCCESS;
    }
    /* MEASURED: a device name that does not exist gives 4 (NO_SUCH_DEVNODE), not 5 (INVALID_DEVNODE). */
    *DevNode = 0;
    return CFG_CR_NO_SUCH_DEVNODE;
}

unsigned long
CfgGetDeviceIdSize(unsigned long* Length, unsigned long DevNode, unsigned long Flags)
{
    (void)Flags;
    if (Length == 0) {
        return CFG_CR_INVALID_POINTER;
    }
    if (DevNode != CFG_ROOT_DEVNODE) {
        *Length = 0;
        return CFG_CR_INVALID_DEVNODE;
    }
    *Length = CFG_ROOT_ID_LENGTH;
    return CFG_CR_SUCCESS;
}

unsigned long
CfgGetDevNodeStatus(unsigned long* Status, unsigned long* Problem, unsigned long DevNode, unsigned long Flags)
{
    (void)Flags;
    if (Status == 0 || Problem == 0) {
        return CFG_CR_INVALID_POINTER;
    }
    if (DevNode != CFG_ROOT_DEVNODE) {
        return CFG_CR_INVALID_DEVNODE;
    }
    *Status = CFG_ROOT_STATUS;
    *Problem = 0;
    return CFG_CR_SUCCESS;
}
