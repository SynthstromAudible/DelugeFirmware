/*
 * Copyright © 2021-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "RZA1/oled/oled_low_level.h"
#include "definitions.h"
#include "deluge/drivers/oled/oled.h"

#include "OSLikeStuff/timers_interrupts/timers_interrupts.h"
#include "RZA1/cache/cache.h"
#include "RZA1/compiler/asm/inc/asm.h"
#include "RZA1/gpio/gpio.h"
#include "RZA1/mtu/mtu.h"
#include "RZA1/uart/sio_char.h"
#include "deluge/drivers/dmac/dmac.h"
#include "deluge/drivers/rspi/rspi.h"
#include "deluge/processing/engines/cv_engine_c_interface.h"
#include "deluge/util/cfunctions.h"

// Keep the drain reservation through CV preemption: otherwise pad producers could
// refill the UART each time CV temporarily cancels SELECT.
static volatile bool oled_waiting_for_pic_tx_drain = false;

bool oledIsWaitingForPicTxDrain()
{
    return oled_waiting_for_pic_tx_drain;
}

static bool cancelUnsentOledSelect();

void setupSPIInterrupts()
{
    setupAndEnableInterrupt(cvSPITransferComplete, INTC_ID_SPRI0 + SPI_CHANNEL_CV * 3, 5);
}

// Coalesce updates only within the same DAC channel. Both channels must survive
// an OLED transfer, and round-robin service prevents a busy channel starving the other.
static volatile uint8_t cv_pending_channels = 0;
static volatile uint32_t cv_pending_data[NUM_PHYSICAL_CV_CHANNELS];
static uint8_t cv_next_channel    = 0;
static uint8_t cv_sending_channel = 0;

static inline bool isCVChannelPending(uint8_t channel)
{
    return cv_pending_channels & (1u << channel);
}

static inline uint8_t nextCVChannel(uint8_t channel)
{
    return (channel + 1) % NUM_PHYSICAL_CV_CHANNELS;
}

void sendCVWord(uint32_t message);
bool sendPriorityCVIfPending();
static void finishOledSettling();

void enqueueCVMessage(int channel, uint32_t message)
{
    ENTER_CRITICAL_SECTION();
    cv_pending_data[channel] = message;
    cv_pending_channels |= 1u << channel;
    // If the bus is idle, kick it off now; otherwise it gets drained at the next inter-transfer
    // boundary, ahead of any queued OLED frames.
    if (cancelUnsentOledSelect() || !spiBusCurrentlySending)
    {
        spiBusCurrentlySending = true;
        sendPriorityCVIfPending();
    }
    EXIT_CRITICAL_SECTION();
}

int oledWaitingForMessage    = OLED_MESSAGE_NONE; // 256 means none.
int oledPendingMessageToSend = 0; // 0 means none. The purpose of this variable is to ensure thread safety.
int last_message_sent        = 0;
uint16_t oledMessageTimeoutTime;
// Watchdog for a lost OLED DMA transfer-complete interrupt (see oledRoutine).
uint16_t oledDmaWatchdogTime;
bool oledDmaWatchdogArmed = false;
// these get optimized out, set em to volatile if you need to keep them for debugging
bool oled_sending = false;
bool cv_sending   = false;

static bool oled_settling = false;
static uint16_t oled_settle_time;

// Bus stall recovery. Every step the shared OLED/CV SPI bus completes bumps spi_bus_progress.
// oledRoutine() measures how long the bus has stayed busy without any such step; past
// SPI_BUS_STALL_TIMEOUT_MS it assumes an interrupt or PIC handshake was lost for good and resets
// the bus state (issue #5474, #3670). Real transfers and handshakes take a few ms, and the
// existing 50 ms PIC retries get several chances first, so this only fires on a genuine stall.
#define SPI_BUS_STALL_TIMEOUT_MS 500
static volatile uint32_t spi_bus_progress = 0;
static uint32_t spi_bus_progress_seen     = 0;
static uint32_t spi_bus_stalled_ticks     = 0;
static uint16_t spi_bus_stall_last_tick   = 0;
// The frame the OLED DMA is reading, kept so a frame cut off by recovery can be re-sent.
static const uint8_t* oled_frame_in_flight = NULL;
// How many times recovery has run since boot. Handy when reading memory from a debugger.
volatile uint32_t spi_bus_stall_recoveries = 0;

static inline void noteSpiBusProgress()
{
    spi_bus_progress++;
}

static void recoverStalledSpiBus();
static void checkSpiBusStall();

static void armOledDmaWatchdog()
{
    oledDmaWatchdogArmed = true;
    oledDmaWatchdogTime  = *TCNT[TIMER_SYSTEM_SLOW] + msToSlowTimerCount(50);
}

// Keep the existing PIC settling interval, but measure it with the hardware clock
// rather than waiting for the low-priority UI timer task (and its audio render clock).
void oledAcknowledgementReceived(uint8_t message)
{
    if (message != oledWaitingForMessage || oled_settling)
    {
        return;
    }
    oled_settling    = true;
    oled_settle_time = *TCNT[TIMER_SYSTEM_SLOW] + msToSlowTimerCount(3);
}

static void serviceOledAcknowledgement()
{
    // Reclaim DMA space even while idle, retaining panel input in its own queue.
    uint8_t message = oledWaitingForMessage == OLED_MESSAGE_NONE ? OLED_MESSAGE_ACK_CONSUMED : oledWaitingForMessage;
    bool received   = uartReplacePendingByte(UART_ITEM_PIC, message, OLED_MESSAGE_ACK_CONSUMED);
    if (oledWaitingForMessage != OLED_MESSAGE_NONE)
    {
        if (received)
        {
            oledAcknowledgementReceived(message);
        }
        if (oled_settling && (int16_t)(*TCNT[TIMER_SYSTEM_SLOW] - oled_settle_time) >= 0)
        {
            finishOledSettling();
        }
    }
}

// Call this before you routinely call uartFlushIfNotSending().
void oledRoutine()
{
    serviceOledAcknowledgement();
    checkSpiBusStall();

    // Staging backpressure only applies before SELECT is committed. DESELECT
    // and retries must proceed so deferred panel input cannot hold CV hostage.
    if (oledPendingMessageToSend == OLED_MESSAGE_SELECT && uartGetRxBufferSpace(UART_ITEM_PIC) < 8)
    {
        // An unsent SELECT does not own the physical bus. Keep CV moving
        // while panel input is deferred; CV completion will retry the frame.
        ENTER_CRITICAL_SECTION();
        if (oledPendingMessageToSend == OLED_MESSAGE_SELECT && sendPriorityCVIfPending())
        {
            oledPendingMessageToSend = 0;
            oled_sending             = false;
        }
        EXIT_CRITICAL_SECTION();
        return;
    }

    if (oledPendingMessageToSend)
    {
        // Keep SELECT cancellable while pad bytes drain. DESELECT must not be
        // postponed: CV is already blocked until that handshake completes.
        if (oledPendingMessageToSend == OLED_MESSAGE_SELECT && uartGetTxBufferFullnessByItem(UART_ITEM_PIC))
        {
            return;
        }
        // Error recovery may abandon a settling wait. A fresh request needs
        // its own acknowledgement and a new settling deadline.
        oled_settling            = false;
        oledWaitingForMessage    = oledPendingMessageToSend; // We'll wait to hear back from the PIC.
        oledPendingMessageToSend = 0;
        last_message_sent        = oledWaitingForMessage;
        oledMessageTimeoutTime   = *TCNT[TIMER_SYSTEM_SLOW] + msToSlowTimerCount(50);
        noteSpiBusProgress();
        // Discard acknowledgements left from an earlier transaction before sending
        // this request. Deferred UI input may have kept them in the receive ring.
        uartReplacePendingByte(UART_ITEM_PIC, oledWaitingForMessage, OLED_MESSAGE_ACK_CONSUMED);
        bufferPICUart(oledWaitingForMessage);
        oled_waiting_for_pic_tx_drain = false;
    }

    else if (oledWaitingForMessage != OLED_MESSAGE_NONE)
    {
        int16_t how_late = (int16_t)(*TCNT[TIMER_SYSTEM_SLOW] - oledMessageTimeoutTime);
        if (!oled_settling && how_late >= 0)
        {
            oledMessageTimeoutTime = *TCNT[TIMER_SYSTEM_SLOW] + msToSlowTimerCount(50);
            last_message_sent      = oledWaitingForMessage;
            bufferPICUart(oledWaitingForMessage);
        }
    }

    // The retries above only re-send the PIC UART SELECT/DESELECT handshake. Nothing re-drives a
    // lost OLED DMA transfer-complete interrupt (oledTransferComplete, a priority-13 DMA IRQ).
    // Under heavy CV-DAC interrupt traffic (priority 5) on the shared SPI bus that completion can
    // be missed, leaving spiBusCurrentlySending stuck true forever: enqueueOLEDFrame
    // then dedups every identical frame and the physical OLED freezes while rendering/sysex keep
    // running (issue #3670).
    //
    // oled_sending with waiting==NONE && pending==0 means an OLED DMA was kicked but hasn't
    // completed (cv_sending is excluded so we never disturb an in-flight CV word). If that state
    // persists far longer than any real transfer (sub-millisecond), treat the completion interrupt
    // as lost and re-drive it.
    else if (oled_sending && spiBusCurrentlySending && oledPendingMessageToSend == 0)
    {
        if (!oledDmaWatchdogArmed)
        {
            armOledDmaWatchdog();
        }
        else if ((int16_t)(*TCNT[TIMER_SYSTEM_SLOW] - oledDmaWatchdogTime) >= 0)
        {
            oledDmaWatchdogArmed = false;
            ENTER_CRITICAL_SECTION();
            // Re-check under lock - the real interrupt may have landed in the meantime.
            if (oled_sending && spiBusCurrentlySending && oledWaitingForMessage == OLED_MESSAGE_NONE
                && oledPendingMessageToSend == 0)
            {
                // Clear the transfer-complete flag so a late/duplicate IRQ can't double-advance, then
                // run the completion path the lost interrupt should have run.
                DMACn(OLED_SPI_DMA_CHANNEL).CHCTRL_n |= DMAC_CHCTRL_0S_CLRTC;
                oledTransferComplete(0);
            }
            EXIT_CRITICAL_SECTION();
        }
    }
    else
    {
        oledDmaWatchdogArmed = false;
    }
}

void oledSelectingComplete()
{
    oledWaitingForMessage = OLED_MESSAGE_NONE;
#if ALPHA_OR_BETA_VERSION
    if (oledFrameQueue[oledFrameQueueReadPos] == NULL)
    {
        FREEZE_WITH_ERROR("OLED frame queue slot is empty");
    }
#endif
    RSPI(SPI_CHANNEL_OLED_MAIN).SPDCR       = 0x20u;              // 8-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPCMD0      = 0b0000011100000010; // 8-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE = 0b01100000;         // 0b00100000;
    // DMACn(OLED_SPI_DMA_CHANNEL).CHCFG_n = 0b00000000001000000000001001101000 | (OLED_SPI_DMA_CHANNEL & 7);

    int transferSize                   = (OLED_MAIN_HEIGHT_PIXELS >> 3) * OLED_MAIN_WIDTH_PIXELS;
    DMACn(OLED_SPI_DMA_CHANNEL).N0TB_n = transferSize; // TODO: only do this once?
    uint32_t dataAddress               = (uint32_t)oledFrameQueue[oledFrameQueueReadPos];
    DMACn(OLED_SPI_DMA_CHANNEL).N0SA_n = dataAddress;
    oled_frame_in_flight               = oledFrameQueue[oledFrameQueueReadPos];
    noteSpiBusProgress();
    oledFrameQueue[oledFrameQueueReadPos] = NULL;
    oledFrameQueueReadPos                 = (oledFrameQueueReadPos + 1) & (OLED_FRAME_QUEUE_SIZE - 1);
    // todo - should only need a flush
    invalidate_range_all_caches(dataAddress, dataAddress + transferSize);
    armOledDmaWatchdog();
    DMACn(OLED_SPI_DMA_CHANNEL).CHCTRL_n |=
        DMAC_CHCTRL_0S_CLRTC | DMAC_CHCTRL_0S_SETEN; // ---- Enable DMA Transfer and clear TC bit ----
}

// Physically pushes one CV word onto the shared SPI peripheral: 32-bit mode, select the DAC, enable the
// RX-complete interrupt, then write the word (which kicks off the transfer). Used by the CV priority path.
void sendCVWord(uint32_t message)
{
    setOutputState(6, 1, false); // Select CV DAC

    RSPI(SPI_CHANNEL_OLED_MAIN).SPDCR  = 0x60u;              // 32-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPCMD0 = 0b0000001100000010; // 32-bit
    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE =
        0b00110010; // 0b11110010;//0b01100010;//0b00100010; // Now we do *not* reset the RX buffer.

    RSPI(SPI_CHANNEL_OLED_MAIN).SPCR |= 1 << 7; // Receive interrupt enable

    RSPI(SPI_CHANNEL_CV).SPDR.LONG = message;
}

// Drains the priority CV slot if one is waiting. Must only be called at an inter-transfer boundary
// (nothing currently on the bus). Gates are released by the completion ISR, after the DAC is deselected.
bool sendPriorityCVIfPending()
{
    if (!cv_pending_channels)
    {
        return false;
    }
    // Round-robin: starting from the channel whose turn it is, send the first one with a word waiting,
    // so a busy channel can't starve the other. Always terminates since at least one channel is pending.
    uint8_t channel = cv_next_channel;
    while (!isCVChannelPending(channel))
    {
        channel = nextCVChannel(channel);
    }
    cv_next_channel = nextCVChannel(channel);
    cv_pending_channels &= ~(1u << channel);
    cv_sending         = true;
    cv_sending_channel = channel;
    sendCVWord(cv_pending_data[channel]);
    return true;
}

void initiateSelectingOled()
{
#if ALPHA_OR_BETA_VERSION

    if (oledWaitingForMessage != OLED_MESSAGE_NONE)
    {
        FREEZE_WITH_ERROR("OLED message already pending");
    }
#endif
    oledPendingMessageToSend      = OLED_MESSAGE_SELECT;
    oled_waiting_for_pic_tx_drain = true;

    // Actual queue position gets moved along in oledSelectingComplete() when that gets called.
}

void sendSPITransferFromQueue()
{
    spiBusCurrentlySending = true;

    // A waiting CV word jumps ahead of any queued OLED frames.
    if (sendPriorityCVIfPending())
    {
        return;
    }
#if ALPHA_OR_BETA_VERSION
    if (oledFrameQueue[oledFrameQueueReadPos] == NULL)
    {
        FREEZE_WITH_ERROR("OLED frame queue slot is empty");
    }
#endif

    // The queue only ever holds OLED frames now.
    oled_sending = true;
    initiateSelectingOled();
}

// Called under the CV enqueue critical section. Cancelling SELECT keeps its
// frame queued, so it resumes after CV without touching the CV queue format.
static bool cancelUnsentOledSelect()
{
    if (oledPendingMessageToSend != OLED_MESSAGE_SELECT || oledWaitingForMessage != OLED_MESSAGE_NONE || cv_sending)
    {
        return false;
    }
    oledPendingMessageToSend = 0;
    oled_sending             = false;
    return true;
}

void oledTransferComplete(uint32_t int_sense)
{
    oledDmaWatchdogArmed = false;
    oled_frame_in_flight = NULL;
    noteSpiBusProgress();

    // If there's another frame queued, just go ahead - unless a CV word is waiting, in which case we
    // deselect so the CV can slip in ahead of the next frame.
    if (!cv_pending_channels && oledFrameQueueWritePos != oledFrameQueueReadPos
        && last_message_sent == OLED_MESSAGE_SELECT)
    {
        oledSelectingComplete();
    }

    // Otherwise, deselect OLED. And when that's finished, we might send some more if there is more.
    else
    {
        oledPendingMessageToSend = OLED_MESSAGE_DESELECT;
    }
}

void cvSPITransferComplete(uint32_t sense)
{

    RSPI(SPI_CHANNEL_OLED_MAIN).SPCR &= ~(1 << 7); // Receive interrupt disable
    noteSpiBusProgress();

    setOutputState(6, 1,
        true); // Deselect CV DAC. We do it here, nice and early, since we might be re-selecting it very soon in
               // sendPriorityCVIfPending(),
    // and a real pulse does need to be sent. This should be safe - I even tried only deselecting it in the instruction
    // preceding the re-selection, and it did work.

    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE |=
        1 << 6; // Reset RX buffer. Slightly weird that we have to do it here, after the transfer? Or not weird?

    // A newer voltage for this channel supersedes the word that just finished.
    // Keep its gate held until the latest word has actually reached the DAC.
    if (!(cv_pending_channels & (1u << cv_sending_channel)))
    {
        cvSent(cv_sending_channel);
    }

    // Drain pending CV before returning to OLED frames.
    if (sendPriorityCVIfPending())
    {
        return;
    }

    // If there's a queued OLED frame, resume sending it; otherwise the bus goes idle.
    if (oledFrameQueueWritePos != oledFrameQueueReadPos)
    {
        oled_sending = true;
        cv_sending   = false;
        initiateSelectingOled();
    }
    else
    {
        spiBusCurrentlySending = false;
        cv_sending             = false;
    }
}

void oledDeselectionComplete()
{
    noteSpiBusProgress();
    oledWaitingForMessage  = OLED_MESSAGE_NONE;
    spiBusCurrentlySending = false;
    oled_sending           = false;
    // A waiting CV word goes out before any more OLED frames.
    if (cv_pending_channels)
    {
        spiBusCurrentlySending = true;
        sendPriorityCVIfPending();
        return;
    }
    // There might be something more to send now...
    if (oledFrameQueueWritePos != oledFrameQueueReadPos)
    {
        sendSPITransferFromQueue();
    }
}

static void finishOledSettling()
{
    oled_settling = false;
    if (oledWaitingForMessage == OLED_MESSAGE_SELECT)
    {
        oledSelectingComplete();
    }
    else if (oledWaitingForMessage == OLED_MESSAGE_DESELECT)
    {
        oledDeselectionComplete();
    }
}

// Runs from oledRoutine(). Counts slow-timer ticks during which the bus is busy and nothing
// has completed. Accumulating deltas (rather than comparing against a deadline) stays correct
// across the 16-bit timer wrapping, as long as oledRoutine() runs at least every ~2 s.
static void checkSpiBusStall()
{
    uint16_t now            = *TCNT[TIMER_SYSTEM_SLOW];
    uint16_t delta          = now - spi_bus_stall_last_tick;
    spi_bus_stall_last_tick = now;

    uint32_t progress = spi_bus_progress;
    if (!spiBusCurrentlySending || progress != spi_bus_progress_seen)
    {
        spi_bus_progress_seen = progress;
        spi_bus_stalled_ticks = 0;
        return;
    }

    spi_bus_stalled_ticks += delta;
    if (spi_bus_stalled_ticks < msToSlowTimerCount(SPI_BUS_STALL_TIMEOUT_MS))
    {
        return;
    }
    spi_bus_stalled_ticks = 0;

    ENTER_CRITICAL_SECTION();
    // Re-check under lock: a completion interrupt may have landed just now.
    if (spiBusCurrentlySending && spi_bus_progress == spi_bus_progress_seen)
    {
        recoverStalledSpiBus();
    }
    EXIT_CRITICAL_SECTION();
}

// Puts the shared SPI bus back into a known state after a stall, then restarts it with a PIC
// DESELECT handshake. When that completes, oledDeselectionComplete() sends any pending CV and
// then any queued OLED frame, exactly as after a normal frame. Called with interrupts masked.
//
// This covers the states the narrower recoveries miss:
//  - a lost CV completion interrupt (cv_sending stuck, which the OLED DMA watchdog skips),
//  - a SELECT or DESELECT the PIC never acknowledges despite the 50 ms resends,
//  - a SELECT stuck behind a UART that never drains,
//  - the bus flagged busy with neither OLED nor CV owning it.
static void recoverStalledSpiBus()
{
    spi_bus_stall_recoveries++;

    // The register macros cast fixed addresses to pointers.
    // NOLINTBEGIN(performance-no-int-to-ptr,readability-math-missing-parentheses)
    // Stop any OLED DMA and drop its interrupt so a late completion can't advance the new state.
    DMACn(OLED_SPI_DMA_CHANNEL).CHCTRL_n |= DMAC0_CHCTRL_n_CLREN | DMAC_CHCTRL_0S_SWRST | DMAC_CHCTRL_0S_CLRTC;
    // oledDMAInit() rewrites the destination after a software reset, so do the same.
    DMACn(OLED_SPI_DMA_CHANNEL).N0DA_n = (uint32_t)&RSPI(SPI_CHANNEL_OLED_MAIN).SPDR.BYTE.LL;
    oledDmaWatchdogArmed               = false;

    // Stop any CV word: no receive interrupt, DAC deselected, RSPI buffers reset.
    RSPI(SPI_CHANNEL_OLED_MAIN).SPCR &= ~(1 << 7);
    setOutputState(6, 1, true);
    RSPI(SPI_CHANNEL_OLED_MAIN).SPBFCR.BYTE |= (1 << 7) | (1 << 6);
    // NOLINTEND(performance-no-int-to-ptr,readability-math-missing-parentheses)

    // A CV word that never completed is sent again. Its value is still in cv_pending_data, and
    // its gate is released once it actually reaches the DAC.
    if (cv_sending)
    {
        cv_pending_channels |= 1u << cv_sending_channel;
    }
    cv_sending = false;

    // A frame cut off mid-transfer would leave the panel half drawn, and the UI won't resend an
    // unchanged frame, so queue it again unless a newer one is already waiting.
    if (oled_frame_in_flight && oledFrameQueueWritePos == oledFrameQueueReadPos)
    {
        oledFrameQueue[oledFrameQueueWritePos] = oled_frame_in_flight;
        oledFrameQueueWritePos                 = (oledFrameQueueWritePos + 1) & (OLED_FRAME_QUEUE_SIZE - 1);
    }
    oled_frame_in_flight = NULL;

    // Restart with a DESELECT. It is safe whether or not the PIC currently has the OLED selected,
    // and oledRoutine() sends it straight away (only SELECT waits on the UART).
    oled_settling                 = false;
    oled_waiting_for_pic_tx_drain = false;
    oledWaitingForMessage         = OLED_MESSAGE_NONE;
    oledPendingMessageToSend      = OLED_MESSAGE_DESELECT;
    oled_sending                  = true;
    spiBusCurrentlySending        = true;
    noteSpiBusProgress();
    spi_bus_progress_seen = spi_bus_progress;
}
