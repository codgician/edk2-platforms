/** @file
 *
 *  Copyright 2022 Cix Technology (Shanghai) Co., Ltd. All Rights Reserved.
 **/

#include "DtbUpdate.h"
#include <Library/FdtLib.h>
#include <Library/HwHarvestLib.h>

STATIC
INT32
fdt_alloc_phandle (
  IN VOID  *Fdt
  )
{
  INT32  Offset;
  INT32  Phandle;

  Phandle = 0;

  for (Offset = FdtNextNode (Fdt, -1, NULL); Offset >= 0;
       Offset = FdtNextNode (Fdt, Offset, NULL))
  {
    Phandle = MAX (Phandle, FdtGetPhandle (Fdt, Offset));
  }

  return Phandle + 1;
}

STATIC
INT32
fdt_set_phandle (
  IN VOID    *Fdt,
  IN UINT32  NodeOffset,
  IN UINT32  Phandle
  )
{
  INT32  Ret;

  Phandle = CpuToFdt32 (Phandle);
  Ret = FdtSetProp (Fdt, NodeOffset, "phandle", &Phandle, sizeof (Phandle));
  if (Ret < 0) {
    return Ret;
  }

  Ret = FdtSetProp (Fdt, NodeOffset, "linux,phandle", &Phandle, sizeof (Phandle));

  return Ret;
}

STATIC
INT32
fdt_create_phandle (
  IN VOID    *Fdt,
  IN UINT32  NodeOffset
  )
{
  INT32  Phandle, Ret;

  Phandle = FdtGetPhandle (Fdt, NodeOffset);
  if (Phandle == 0) {
    Phandle = fdt_alloc_phandle (Fdt);
    Ret     = fdt_set_phandle (Fdt, NodeOffset, Phandle);

    if (Ret < 0) {
      DEBUG (
             (
              DEBUG_INFO,
              "%a: Can't set phandle %d: %a\n",
              __FUNCTION__,
              Phandle,
              FdtStrerror (Ret)
             )
             );
      return 0;
    }
  }

  return Phandle;
}

UINT32
fdt_check_header_ext_si (
  VOID  *fdt
  )
{
  UINT64  fdt_start, fdt_end;
  UINT32  sum;

  fdt_start = (UINT64)fdt;

  if (fdt_start + FdtTotalSize (fdt) <= fdt_start) {
    return FDT_ERR_BADOFFSET;
  }

  fdt_end = fdt_start + FdtTotalSize (fdt);

  if (!(sum = ADD_OF (FdtOffsetDtStruct (fdt), FdtSizeDtStruct (fdt)))) {
    return FDT_ERR_BADOFFSET;
  } else {
    if (CHECK_ADD64 (fdt_start, sum)) {
      return FDT_ERR_BADOFFSET;
    } else if (fdt_start + sum > fdt_end) {
      return FDT_ERR_BADOFFSET;
    }
  }

  if (!(sum = ADD_OF (FdtOffsetDtStrings (fdt), FdtSizeDtStrings (fdt)))) {
    return FDT_ERR_BADOFFSET;
  } else {
    if (CHECK_ADD64 (fdt_start, sum)) {
      return FDT_ERR_BADOFFSET;
    } else if (fdt_start + sum > fdt_end) {
      return FDT_ERR_BADOFFSET;
    }
  }

  if (fdt_start + FdtOffsetMemRsvmap (fdt) > fdt_end) {
    return FDT_ERR_BADOFFSET;
  }

  return 0;
}

VOID
EnableDtbNode (
  IN  VOID         *fdt,
  IN  CONST CHAR8  *NodePath
  )
{
  INT32  Node;
  INT32  Rc;

  Node = FdtPathOffset (fdt, NodePath);
  if (Node < 0) {
    DEBUG (
           (DEBUG_ERROR, "%a: failed to locate DT path '%a': %a\n",
            __FUNCTION__, NodePath, FdtStrerror (Node))
           );
    return;
  }

  Rc = FdtSetPropString (fdt, Node, "status", "okay");
  if (Rc < 0) {
    DEBUG ((DEBUG_ERROR, "%a: failed to set status to 'disabled' on '%a': %a\n", __FUNCTION__, NodePath, FdtStrerror (Rc)));
  }
}

STATIC
VOID
UpdateDtbNodeInterrupts (
  IN  VOID         *fdt,
  IN  CONST CHAR8  *NodePath
  )
{
  INT32  Node;
  INT32  Rc;
  UINT8  Interrupt[12] = { 0, 0, 0, 0, 0, 0, 0x1, 0x2A, 0, 0, 0, 0x4 };// INTID 298

  Node = FdtPathOffset (fdt, NodePath);
  if (Node < 0) {
    DEBUG (
           (DEBUG_ERROR, "%a: failed to locate DT path '%a': %a\n",
            __FUNCTION__, NodePath, FdtStrerror (Node))
           );
    return;
  }

  Rc = FdtSetProp (fdt, Node, "interrupts", Interrupt, 12);
  if (Rc < 0) {
    DEBUG ((DEBUG_ERROR, "%a: failed to update interrupts on '%a': %a\n", __FUNCTION__, NodePath, FdtStrerror (Rc)));
  }
}

VOID
DisableDtbNode (
  IN  VOID         *fdt,
  IN  CONST CHAR8  *NodePath
  )
{
  INT32  Node;
  INT32  Rc;

  Node = FdtPathOffset (fdt, NodePath);
  if (Node < 0) {
    DEBUG (
           (DEBUG_ERROR, "%a: failed to locate DT path '%a': %a\n",
            __FUNCTION__, NodePath, FdtStrerror (Node))
           );
    return;
  }

  Rc = FdtSetPropString (fdt, Node, "status", "disabled");
  if (Rc < 0) {
    DEBUG ((DEBUG_ERROR, "%a: failed to set status to 'disabled' on '%a': %a\n", __FUNCTION__, NodePath, FdtStrerror (Rc)));
  }
}

VOID
NpuHarvest (
  IN  VOID         *fdt,
  IN  CONST CHAR8  *NodePath,
  IN  UINT8        HarvestInfoValue
  )
{
  INT32  Node;
  UINT32  FdtValue;
  INT32  Rc;

  Node = FdtPathOffset (fdt, NodePath);
  if (Node < 0) {
    DEBUG (
           (DEBUG_ERROR, "%a: failed to locate DT path '%a': %a\n",
            __FUNCTION__, NodePath, FdtStrerror (Node))
           );
    return;
  }

  FdtValue = CpuToFdt32 (HarvestInfoValue);
  Rc = FdtSetProp (fdt, Node, "core_mask", &FdtValue, sizeof (FdtValue));
  if (Rc < 0) {
    DEBUG ((DEBUG_ERROR, "%a: failed to set status to 'disabled' on '%a': %a\n", __FUNCTION__, NodePath, FdtStrerror (Rc)));
  }
}

EFI_STATUS
UpdateUART2Interrupts (
  IN  VOID  *fdt
  )
{
  EFI_STATUS  Status = EFI_SUCCESS;

  UpdateDtbNodeInterrupts (fdt, "/soc@0/uart@040d0000");
  // InterruptsDtbNodeUpdate(fdt, "/soc@0/uart@040d0000",1,298);//cl21248 uart intid

  return Status;
}

STATIC
VOID
DbtNodePropRm (
  IN  VOID         *Fdt,
  IN  CONST CHAR8  *DeviceNodeName0,
  IN  CONST CHAR8  *DeviceNodeName1,
  IN  CONST CHAR8  *PropName
  )
{
  INT32  Node, NodeIdle;
  INT32  PhandleVal, Phandle[2] = { 0, 0 }, Error;

  NodeIdle = FdtPathOffset (Fdt, DeviceNodeName0);
  if (NodeIdle <= 0) {
    DEBUG (
           (
            DEBUG_INFO,
            "%a: Failed to find path %a: %a\n",
            __FUNCTION__,
            DeviceNodeName0,
            FdtStrerror (NodeIdle)
           )
           );
    return;
  }

  PhandleVal = FdtGetPhandle (Fdt, NodeIdle);
  if (PhandleVal <= 0) {
    PhandleVal = fdt_create_phandle (Fdt, NodeIdle);
    if (!PhandleVal) {
      DEBUG (
             (
              DEBUG_INFO,
              "%a: Failed to create Phandle %s: %a\n",
              __FUNCTION__,
              DeviceNodeName0,
              FdtStrerror (PhandleVal)
             )
             );
      return;
    }
  }

  DEBUG ((DEBUG_INFO, "%a: Phandle : %d\n", __FUNCTION__, PhandleVal));

  Node = FdtPathOffset (Fdt, DeviceNodeName1);
  if (Node <= 0) {
    DEBUG (
           (
            DEBUG_INFO,
            "%a: Failed to find path %s: %a\n",
            __FUNCTION__,
            DeviceNodeName1,
            FdtStrerror (Node)
           )
           );
    return;
  }

 #if 1
  Phandle[0] = CpuToFdt32 (PhandleVal);
  Error      = FdtSetProp (Fdt, Node, PropName, Phandle, sizeof (Phandle));
  if (Error != 0) {
    DEBUG (
           (
            DEBUG_INFO,
            "%a: Failed to delete property %a: %a\n",
            __FUNCTION__,
            PropName,
            FdtStrerror (Error)
           )
           );
    return;
  }

 #endif
}

typedef struct {
    UINT8 HarvestStatus;
    UINT8 HarvestInfoValue;
} NpuCoreStatus;

NpuCoreStatus NpuStatus[] = {
  {3, 0},
  {2, 1},
  {1, 2},
  {0, 3}
};

EFI_STATUS
UpdateDtbStatus (
  IN  VOID  *fdt
  )
{
  UINT32 NpuHarvestStatus = 0;
  UINT32 HarvestInfoValue = 3;
  // PCIE
  if (IsIpHarvested (PcieX8)) {
    DisableDtbNode (fdt, DT_NODE_PCIEX8_RC);
  }

  // NPU
  NpuHarvestStatus = (IsIpHarvested (NpuCore0)<<1)|IsIpHarvested (NpuCore1_2);
  if (NpuHarvestStatus) {
    for(UINT32 i = 0; i < 4; i++) {
      if (NpuHarvestStatus == NpuStatus[i].HarvestStatus) {
        HarvestInfoValue = NpuStatus[i].HarvestInfoValue;
        break;
      }
    }
    NpuHarvest (fdt, DT_NODE_AIPU, HarvestInfoValue);
  }

  // AUDIO
  if (IsIpHarvested (Audio)) {
    DisableDtbNode (fdt, DT_NODE_HIFI5);
    DisableDtbNode (fdt, DT_NODE_MBOX_AP2DSP);
    DisableDtbNode (fdt, DT_NODE_MBOX_DSP2AP);
    DisableDtbNode (fdt, DT_NODE_AUDSS_CRU);
    DisableDtbNode (fdt, DT_NODE_AUDSS_CLK);
    DisableDtbNode (fdt, DT_NODE_AUDSS_RST);
    DisableDtbNode (fdt, DT_NODE_AUDSS_DMAC);
    DisableDtbNode (fdt, DT_NODE_IPB_HDA);
    DisableDtbNode (fdt, DT_NODE_I2S0);
    DisableDtbNode (fdt, DT_NODE_I2S1);
    DisableDtbNode (fdt, DT_NODE_I2S2);
    DisableDtbNode (fdt, DT_NODE_I2S3);
    DisableDtbNode (fdt, DT_NODE_I2S4);
    DisableDtbNode (fdt, DT_NODE_I2S5);
    DisableDtbNode (fdt, DT_NODE_I2S6);
    DisableDtbNode (fdt, DT_NODE_I2S7);
    DisableDtbNode (fdt, DT_NODE_I2S8);
    DisableDtbNode (fdt, DT_NODE_I2S9);
    DisableDtbNode (fdt, DT_NODE_CODEC_ALC5682);
    DisableDtbNode (fdt, DT_NODE_SOUND);
  }

  // DPU
  if (IsIpHarvested (DpuCore0)) {
    DisableDtbNode (fdt, DT_NODE_DPU0);
    DisableDtbNode (fdt, DT_NODE_AEU0);
    DisableDtbNode (fdt, DT_NODE_DP0);
  }

  if (IsIpHarvested (DpuCore1)) {
    DisableDtbNode (fdt, DT_NODE_DPU1);
    DisableDtbNode (fdt, DT_NODE_AEU1);
    DisableDtbNode (fdt, DT_NODE_DP1);
  }

  if (IsIpHarvested (DpuCore2)) {
    DisableDtbNode (fdt, DT_NODE_DPU2);
    DisableDtbNode (fdt, DT_NODE_AEU2);
    DisableDtbNode (fdt, DT_NODE_DP2);
  }

  if (IsIpHarvested (DpuCore3)) {
    DisableDtbNode (fdt, DT_NODE_DPU3);
    DisableDtbNode (fdt, DT_NODE_AEU3);
    DisableDtbNode (fdt, DT_NODE_DP3);
  }

  if (IsIpHarvested (DpuCore4)) {
    DisableDtbNode (fdt, DT_NODE_DPU4);
    DisableDtbNode (fdt, DT_NODE_AEU4);
    DisableDtbNode (fdt, DT_NODE_DP4);
  }

  // ISP
  if (IsIpHarvested (Isp)) {
    DisableDtbNode (fdt, DT_NODE_ISP);
    DisableDtbNode (fdt, DT_NODE_ISP_CONFIG);
    DisableDtbNode (fdt, DT_NODE_ISP_ISPMEM);
    DisableDtbNode (fdt, DT_NODE_IMGSENSOR00);
    DisableDtbNode (fdt, DT_NODE_MOTOR0);
    DisableDtbNode (fdt, DT_NODE_IMGSENSOR01);
    DisableDtbNode (fdt, DT_NODE_IMGSENSOR02);
    DisableDtbNode (fdt, DT_NODE_IMGSENSOR03);
    DisableDtbNode (fdt, DT_NODE_CIX_VI_HW);
  }

  return EFI_SUCCESS;
}

EFI_STATUS
UpdateCpuDtbStatus (
  IN  VOID  *fdt
  )
{
  EFI_STATUS  Status = EFI_SUCCESS;
  UINT32      CpuId, Index, CpuMask, CpuNum = 8;

  CpuMask = MmioRead32 (PMCTRL_S5_BASE_ADDRESS + 0x504) & 0xff;

  DbtNodePropRm (fdt, "/cpus/idle-states/cpu-sleep-1", "/cpus/cpu4@400", "cpu-idle-states");
  if (CpuMask == 0x0) {
    return Status;
  }

  for (Index = 0; Index < CpuNum; Index++) {
    CpuId   = CpuMask & 0x1;
    CpuMask = CpuMask >> 0x1;

    if (CpuId == 0x0) {
      continue;
    }

    CpuId = 4 + Index;
    switch (CpuId) {
      case 0:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu0@0", "cpu-idle-states");
        break;
      case 4:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu4@400", "cpu-idle-states");
        break;
      case 5:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu5@500", "cpu-idle-states");
        break;
      case 6:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu6@600", "cpu-idle-states");
        break;
      case 7:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu7@700", "cpu-idle-states");
        break;
      case 8:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu8@800", "cpu-idle-states");
        break;
      case 9:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu9@900", "cpu-idle-states");
        break;
      case 10:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu10@a00", "cpu-idle-states");
        break;
      case 11:
        DbtNodePropRm (fdt, "/cpus/idle-states/cpu-standby-0", "/cpus/cpu11@b00", "cpu-idle-states");
        break;
      default:
        break;
    }
  }

  return Status;
}

VOID
DumpCpuDtbStatus (
  VOID  *fdt
  )
{
  INT32         Node;
  const UINT32  *PropU32;
  INT32         len;

  Node    = FdtPathOffset (fdt, "/cpus/cpu4@400");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu4 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu5@500");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu5 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu6@600");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu6 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu7@700");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu7 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu8@800");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu8 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu9@900");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu9 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu10@a00");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu10 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));

  Node    = FdtPathOffset (fdt, "/cpus/cpu11@b00");
  PropU32 = FdtGetProp (fdt, Node, "cpu-idle-states", &len);
  DEBUG ((DEBUG_INFO, "cpu11 cpu-idle-states : 0x%x 0x%x \n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1])));
}

VOID
DumpDpuDtbStatus (
  VOID  *fdt
  )
{
  INT32        Node;
  CONST CHAR8  *ProptyValue;
  INT32        len;

  Node        = FdtPathOffset (fdt, DT_NODE_DPU0);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DPU0 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AEU0);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "AEU0 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DP0);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DP0 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DPU1);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DPU1 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AEU1);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "AEU1 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DP1);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DP1 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DPU2);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DPU2 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AEU2);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "AEU2 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DP2);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DP2 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DPU3);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DPU3 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AEU3);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "AEU3 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DP3);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DP3 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DPU4);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DPU4 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AEU4);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "AEU4 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_DP4);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DP4 : %a\n", ProptyValue));
}

VOID
DumpAudioDtbStatus (
  VOID  *fdt
  )
{
  INT32        Node;
  CONST CHAR8  *ProptyValue;
  INT32        len;

  Node        = FdtPathOffset (fdt, DT_NODE_HIFI5);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "hifi5 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_MBOX_AP2DSP);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "AP2DSP :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_MBOX_DSP2AP);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DSP2AP :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AUDSS_CRU);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "CRU :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_AUDSS_DMAC);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "DMAC :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_IPB_HDA);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "IPB HDA :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S0);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s0 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S1);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s1 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S2);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s2 :%a\n", ProptyValue));
  Node        = FdtPathOffset (fdt, DT_NODE_I2S3);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s3 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S4);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s4 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S5);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s5 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S6);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s6 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S7);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s7 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S8);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s8 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_I2S9);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "i2s9 :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_SOUND);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "sound :%a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_CODEC_ALC5682);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "alc5628 :%a\n", ProptyValue));
}

VOID
DumpNpuDtbStatus (
  VOID  *fdt
  )
{
  INT32        Node;
  const UINT32  *PropU32;
  INT32        len;

  Node        = FdtPathOffset (fdt, DT_NODE_AIPU);
  PropU32 = FdtGetProp (fdt, Node, "harvest_info", &len);
  DEBUG ((DEBUG_INFO, "harvest_info : 0x%x\n", Fdt32ToCpu (PropU32[0])));
}

VOID
DumpIspDtbStatus (
  VOID  *fdt
  )
{
  INT32        Node;
  CONST CHAR8  *ProptyValue;
  INT32        len;

  Node        = FdtPathOffset (fdt, DT_NODE_ISP);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "isp : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_ISP_CONFIG);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "armcb_config : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_ISP_ISPMEM);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "armcb_ispmem : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_MOTOR0);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "moror0@40 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_IMGSENSOR00);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "imgsensor00@34 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_IMGSENSOR01);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "imgsensor01@38 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_IMGSENSOR02);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "imgsensor02@36 : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_IMGSENSOR03);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "imgsensor03@3a : %a\n", ProptyValue));

  Node        = FdtPathOffset (fdt, DT_NODE_CIX_VI_HW);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "cix_vi_hw : %a\n", ProptyValue));
}

VOID
DumpDtbStatusSi (
  VOID  *fdt
  )
{
  INT32        Node;
  CONST CHAR8  *ProptyValue;
  // const UINT32  *PropU32;
  INT32  len;

  DumpAudioDtbStatus (fdt);
  DumpDpuDtbStatus (fdt);
  DumpNpuDtbStatus (fdt);
  DumpIspDtbStatus (fdt);

  Node        = FdtPathOffset (fdt, DT_NODE_PCIEX8_RC);
  ProptyValue = FdtGetProp (fdt, Node, "status", &len);
  DEBUG ((DEBUG_INFO, "pcie X8 : %a\n", ProptyValue));

  // Node    = FdtPathOffset (fdt, "/soc@0/uart@040d0000");
  // PropU32 = FdtGetProp (fdt, Node, "interrupts", &len);
  // DEBUG ((DEBUG_INFO, "uart2 interrupts : 0x%x 0x%x 0x%x\n", Fdt32ToCpu (PropU32[0]), Fdt32ToCpu (PropU32[1]), Fdt32ToCpu (PropU32[2])));
}

EFI_STATUS
UpdateDtbSi (
  VOID   *fdt,
  UINTN  *ImageSize
  )
{
  EFI_STATUS  Status;
  INT32       ret;
  UINT32      PaddSize;

  ret = FdtCheckHeader (fdt) || fdt_check_header_ext_si (fdt);
  if (ret) {
    DEBUG ((EFI_D_ERROR, "ERROR: Invalid device tree header ...\n"));
    return EFI_NOT_FOUND;
  }

  /* Add padding to make space for new nodes and properties. */
  PaddSize = ADD_OF (FdtTotalSize (fdt), DTB_PAD_SIZE);

  ret = FdtOpenInto (fdt, fdt, PaddSize);
  if (ret != 0) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to move/resize dtb buffer ...\n"));
    return EFI_BAD_BUFFER_SIZE;
  }

  Status = UpdateDtbStatus (fdt);

  ret = FdtPack (fdt);
  if (ret != 0) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to pack dtb ...\n"));
    return EFI_ABORTED;
  }

  *ImageSize = FdtTotalSize (fdt);
  return EFI_SUCCESS;
}
