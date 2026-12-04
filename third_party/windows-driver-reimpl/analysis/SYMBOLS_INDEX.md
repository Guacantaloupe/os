# Public-PDB symbol index

Index of every driver whose Microsoft public PDB was downloaded and dumped offline
(cache: C:\Users\scree\Downloads\pj\symbols, 49 PDBs; dump: analysis/<name>_symbols.txt).
Column "key symbols" lists the entries that pinned down a contract.

| driver | symbols | key symbols (evidence) |
|---|---|---|
| acpidev | 146 |  |
| acpitime | 83 | _GCP/_GRT/_GRT method set |
| amdgpio2 | 121 | GpioClxExportedInterfaces, GPIOClx_BIND_INFO, AMDGpioQuerySetControllerInformation |
| amdi2c | 239 | PbcRequest*, ControllerInitialize, SendDownResetIrp |
| amdxata | 129 |  |
| applockerfltr | 161 |  |
| asyncmac | 179 |  |
| beep | 60 |  |
| displaymux | 100 | DMQU/DMCF ACPI methods |
| drmkaud | 0 | (no public symbols) |
| errdev | 99 | (WPP + FxStub only) |
| genericusbfn | 96 | UsbFnKmClassLibRegisterClassDevice, AssignS0IdleSettings |
| genpass | 87 | (WPP + FxStub only) |
| hnswfpdriver | 76 |  |
| hyperkbd | 115 |  |
| iagpio | 190 | CHTController::*, ControllerLibrary<CHTController>::*, GpioQueryControllerInformation |
| ialpssi_gpio | 155 | GpioLptLp*, McGenControlCallbackV2 |
| mshidkmdf | 53 |  |
| mshidumdf | 82 |  |
| mspclock | 167 |  |
| mspqm | 65 |  |
| mssecwfp | 267 | FwpsCalloutRegister0 table, classify callbacks |
| mstee | 69 |  |
| mtconfig | 97 | MTConfigSendCmd, MTConfigBuildCommand, IoctlRequestCompletion |
| mvumis | 121 |  |
| ndisvirtualbus | 129 | NmrRegisterProvider, Create/RemoveVirtualAdapter |
| null | 114 |  |
| pciide | 40 | GenericIdeChannelEnabled, GenericIdeGetControllerProperties |
| percsas2i | 149 |  |
| pktmonapi | 132 |  |
| pnpmem | 110 | MmAddPhysicalMemory path |
| portcfg | 123 |  |
| pvscsii | 270 |  |
| rasacd | 127 |  |
| sfloppy | 99 |  |
| sisraid2 | 88 |  |
| sisraid4 | 229 |  |
| stexstor | 86 |  |
| swenum | 52 | KS bus enumerator dispatch |
| vmgencounter | 80 |  |
| vmgid | 70 |  |
| vms3cap | 48 |  |
| volume | 36 |  |
| vrd | 107 |  |
| wdainisdrv | 251 | FwpsRedirectHandleCreate0, QueryConnectionRedirectState |
| windowstrustedrtproxy | 58 |  |
| winmad | 206 | WmProvider*, WmReg*, WmIoDeviceControl |
| wmiacpi | 109 | WMILIB context callbacks |
| wsdprint | 127 |  |
| wsdscan | 142 | WsSF extension, power sub-machine |

## Usage rules

1. Read the symbol table before the disassembly: function boundaries and names come for free.
2. C++ drivers (iagpio) even expose class names and full prototypes, so structures can be reconstructed from the PDB rather than guessed.
3. Public PDBs carry names and addresses only - no types, no locals. Register bit fields still need the disassembly.
