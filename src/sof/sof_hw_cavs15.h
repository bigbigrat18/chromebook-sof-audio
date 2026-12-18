// SPDX-License-Identifier: BSD-3-Clause
//
// Register map for the Intel cAVS 1.5 audio DSP (Apollo Lake / Gemini Lake).
//
// Values taken from the Linux kernel's sound/soc/sof/intel/hda.h and apl.c,
// which are dual licensed (GPL-2.0-only OR BSD-3-Clause); used here under
// BSD-3-Clause. Copyright(c) 2017-2018 Intel Corporation.
//
// All offsets are relative to the ADSP BAR (PCI BAR4) unless noted.

#pragma once

#include "sof_types.h"

// --- General DSP registers ---
#define CAVS_REG_ADSPCS 0x04  // DSP control & status
#define CAVS_REG_ADSPIC 0x08  // DSP interrupt control
#define CAVS_REG_ADSPIS 0x0C  // DSP interrupt status

#define CAVS_ADSPIC_IPC SOF_BIT(0)
#define CAVS_ADSPIS_IPC SOF_BIT(0)
#define CAVS_ADSPIS_CL_DMA SOF_BIT(1)

// ADSPCS fields for a core mask "cm"
#define CAVS_ADSPCS_CRST(cm) ((uint32_t)(cm) << 0)    // core reset (1 = in reset)
#define CAVS_ADSPCS_CSTALL(cm) ((uint32_t)(cm) << 8)  // core stall (1 = stalled)
#define CAVS_ADSPCS_SPA(cm) ((uint32_t)(cm) << 16)    // set power active
#define CAVS_ADSPCS_CPA(cm) ((uint32_t)(cm) << 24)    // current power active

// --- Host <-> DSP IPC registers ---
#define CAVS_REG_HIPCT 0x40   // DSP -> host: target (DSP initiated message)
#define CAVS_REG_HIPCTE 0x44  // DSP -> host: target extension
#define CAVS_REG_HIPCI 0x48   // host -> DSP: initiator
#define CAVS_REG_HIPCIE 0x4C  // host -> DSP: initiator extension (DONE bit)
#define CAVS_REG_HIPCCTL 0x50 // IPC interrupt control

#define CAVS_HIPCT_BUSY SOF_BIT(31)
#define CAVS_HIPCT_MSG_MASK 0x7FFFFFFFu
#define CAVS_HIPCTE_MSG_MASK 0x3FFFFFFFu
#define CAVS_HIPCI_BUSY SOF_BIT(31)
#define CAVS_HIPCI_MSG_MASK 0x7FFFFFFFu
#define CAVS_HIPCIE_DONE SOF_BIT(30)
#define CAVS_HIPCIE_MSG_MASK 0x3FFFFFFFu
#define CAVS_HIPCCTL_DONE SOF_BIT(1)
#define CAVS_HIPCCTL_BUSY SOF_BIT(0)

// --- ROM boot protocol ---
#define CAVS_ROM_IPC_CONTROL 0x01000000u
#define CAVS_ROM_IPC_PURGE_FW 0x00004000u

// --- SRAM windows ---
#define CAVS_SRAM_WINDOW_OFFSET(x) (0x80000u + (uint32_t)(x) * 0x20000u)
#define CAVS_MBOX_OFFSET CAVS_SRAM_WINDOW_OFFSET(0)
#define CAVS_SRAM_REG_ROM_STATUS (CAVS_MBOX_OFFSET + 0x0)
#define CAVS_SRAM_REG_ROM_ERROR (CAVS_MBOX_OFFSET + 0x4)
#define CAVS_SRAM_REG_FW_STATUS (CAVS_MBOX_OFFSET + 0x4)
#define CAVS_MBOX_UPLINK_OFFSET 0x81000u  // first DSP->host mailbox (FW_READY)

// Firmware status register (FSR) decoding
#define CAVS_FSR_STATE(x) ((x) & 0x00FFFFFFu)
#define CAVS_FSR_WAIT_STATE(x) (((x) >> 24) & 0xFu)
#define CAVS_FSR_MODULE(x) (((x) >> 28) & 0x7u)
#define CAVS_FSR_HALTED SOF_BIT(31)
#define CAVS_FSR_STATE_INIT_DONE 0x1u
#define CAVS_FSR_STATE_FW_ENTERED 0x5u

// --- SSP ---
#define CAVS_SSP_BASE_OFFSET 0x2000u
#define CAVS_SSP_DEV_MEM_SIZE 0x1000u
#define CAVS_SSP_SSC1_OFFSET 0x4u
#define CAVS_SSP_COUNT 6
#define CAVS_SSP_SET_CBP_CFP (SOF_BIT(25) | SOF_BIT(24))  // SCLK + SFRM consumer

// --- Chip description (apl_chip_info) ---
#define CAVS_CORES_NUM 2
#define CAVS_INIT_CORE_MASK 0x1u
#define CAVS_HOST_MANAGED_CORES_MASK 0x3u

// --- Timeouts / polling ---
#define CAVS_POLL_INTERVAL_US 500u
#define CAVS_RESET_TIMEOUT_US 50000u
#define CAVS_PD_TIMEOUT_US 50000u
#define CAVS_INIT_TIMEOUT_US 500000u
#define CAVS_ROM_INIT_TIMEOUT_US 150000u
#define CAVS_BASEFW_TIMEOUT_US 3000000u
#define CAVS_FW_BOOT_ATTEMPTS 3

// HDA stream format used by the code loader: 48 kHz, 32-bit, 1 channel.
#define CAVS_CL_STREAM_FORMAT 0x40u
