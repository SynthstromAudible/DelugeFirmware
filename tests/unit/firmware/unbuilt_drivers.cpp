// The hardware's drivers, which the instrument tests don't build: the display's and CV's links, the serial ports, the
// audio codec's buffers, the flash, interrupts and caches, the encoders' interrupts, USB audio and the USB host stack.
// Each function has the firmware's signature and fails the test which calls it (unbuilt.h); each variable has its
// type and the value its driver gives it.
#include "drivers/usb/usb_audio.h"
#include "firmware_host.h"
#include "hid/encoders.h"
#include "storage/flash_storage.h"
#include "unbuilt.h"

extern "C" {
#include "RZA1/cache/cache.h"
#include "RZA1/cpu_specific.h"
#include "RZA1/gpio/gpio.h"
#include "RZA1/intc/devdrv_intc.h"
#include "RZA1/mtu/mtu.h"
#include "RZA1/oled/oled_low_level.h"
#include "RZA1/spibsc/r_spibsc_flash_api.h"
#include "RZA1/uart/sio_char.h"
#include "RZA1/usb/r_usb_basic/r_usb_basic_if.h"
#include "RZA1/usb/r_usb_basic/src/hw/inc/r_usb_reg_access.h"
#include "RZA1/usb/r_usb_hmidi/src/inc/r_usb_hmidi.h"
#include "RZA1/usb/userdef/r_usb_hmidi_config.h"
#include "drivers/oled/oled.h"
#include "drivers/rspi/rspi.h"
#include "drivers/ssi/ssi.h"
#include "drivers/uart/uart.h"
}

// The names are the firmware's.
// NOLINTBEGIN(readability-identifier-naming)

// The USB host stack's, declared by the firmware where it uses them (midi_engine.cpp).
extern "C" {
usb_regadr_t usb_hstd_get_usb_ip_adr(uint16_t ipno);
void change_destination_of_send_pipe(usb_utr_t* ptr, uint16_t pipe, uint16_t* tbl, int32_t sq);
void usb_send_start_rohan(usb_utr_t* ptr, uint16_t pipe, uint8_t const* data, int32_t size);
}

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
extern "C" {
// The OLED's and CV's link (drivers/oled/oled.c, RZA1/oled/oled_low_level.c).
void enqueueOLEDFrame(const uint8_t* /*image*/) {
	unbuiltFirmware();
}
void enqueueCVMessage(int /*channel*/, uint32_t /*message*/) {
	unbuiltFirmware();
}
// Sends the display's image down its link, which with no panel on it has nothing to send to.
void oledRoutine() {
}
// The CV outputs' DAC is on the same link. The host has none, and what's sent to it goes nowhere, as a device's
// settings reset sends each output's voltage (FlashStorage::resetSettings()).
void R_RSPI_SendBasic32(uint8_t /*channel*/, uint32_t /*data*/) {
}
void R_RSPI_WaitEnd(uint8_t /*channel*/) {
}
volatile uint8_t oledFrameQueueReadPos = 0;
uint8_t oledFrameQueueWritePos = 0;
volatile bool spiBusCurrentlySending = false;
int oledWaitingForMessage = OLED_MESSAGE_NONE;

// The serial ports: the PIC's, which drives the pads and LEDs, MIDI's and the debug one (drivers/uart/uart.c,
// RZA1/uart/sio_char.c).
uint8_t uartGetChar(int32_t /*item*/, char* /*readData*/) {
	unbuiltFirmware();
}
int32_t uartGetTxBufferFullnessByItem(int32_t /*item*/) {
	unbuiltFirmware();
}
// Nothing is connected to the serial ports, and what's written to one goes nowhere: its buffer is always empty, e.g.
// for the MIDI a MIDI clip's knob sends (MidiEngine::sendSerialMidi()).
int32_t uartGetTxBufferSpace(int32_t item) {
	// The two buffers are the same size, for now.
	return item == UART_ITEM_MIDI ? MIDI_TX_BUFFER_SIZE : PIC_TX_BUFFER_SIZE; // NOLINT(bugprone-branch-clone)
}
// Sends what's buffered down the port, which leaves it whether or not anything is on the other end.
void uartFlushIfNotSending(int32_t item) {
	uartItems[item].txBufferReadPos = uartItems[item].txBufferWritePos;
}
void uartPrint(char const* /*output*/) {
	unbuiltFirmware();
}
void uartPrintNumber(int32_t /*number*/) {
	unbuiltFirmware();
}
void uartPrintln(char const* /*output*/) {
	unbuiltFirmware();
}
void uartPrintlnFloat(float /*number*/) {
	unbuiltFirmware();
}
struct UartItem uartItems[NUM_UART_ITEMS] = {};
char midiTxBuffer[MIDI_TX_BUFFER_SIZE] = {};
uint8_t picTxBuffer[PIC_TX_BUFFER_SIZE] = {};

// The audio codec's DMA buffers (drivers/ssi/ssi.c).
void* getTxBufferCurrentPlace() {
	unbuiltFirmware();
}
void* getRxBufferCurrentPlace() {
	unbuiltFirmware();
}
int32_t* getTxBufferStart() {
	unbuiltFirmware();
}
int32_t* getTxBufferEnd() {
	unbuiltFirmware();
}
int32_t* getRxBufferStart() {
	unbuiltFirmware();
}
int32_t* getRxBufferEnd() {
	unbuiltFirmware();
}

// The timers' registers, which don't run (host/RZA1/mtu/mtu.h).
struct st_mtu2 host_mtu2 = {};

// The flash, the GPIO pins, interrupts and caches.
int32_t R_SFLASH_EraseSector(uint32_t /*addr*/, uint32_t /*ch_no*/, uint32_t /*dual*/, uint8_t /*data_width*/,
                             uint8_t /*addr_mode*/) {
	unbuiltFirmware();
}
int32_t R_SFLASH_ByteProgram(uint32_t /*addr*/, uint8_t* /*buf*/, int32_t /*size*/, uint32_t /*ch_no*/,
                             uint32_t /*dual*/, uint8_t /*data_width*/, uint8_t /*addr_mode*/) {
	unbuiltFirmware();
}
// An output pin, e.g. a gate output's, which a device's settings reset sets: the host has none.
void setOutputState(uint8_t /*p*/, uint8_t /*q*/, uint16_t /*state*/) {
}
int32_t R_INTC_Enable(uint16_t /*int_id*/) {
	unbuiltFirmware();
}
void invalidate_range_all_caches(uintptr_t /*start*/, uintptr_t /*end*/) {
	unbuiltFirmware();
}

// USB audio (drivers/usb/usb_audio.cpp) and the USB host stack (RZA1/usb). No USB device is connected, so the host
// stack's endpoint table isn't read.
// A USB audio session is active only while a host has started one: none has, unless a test starts a multitrack one.
bool usbAudioActive(void) {
	return firmware_host::usbMultitrackSession();
}
// The MIDI engine's constructor asks for the USB controller's registers as the firmware starts. There are none.
usb_regadr_t usb_hstd_get_usb_ip_adr(uint16_t /*ipno*/) {
	return nullptr;
}
void change_destination_of_send_pipe(usb_utr_t* /*ptr*/, uint16_t /*pipe*/, uint16_t* /*tbl*/, int32_t /*sq*/) {
	unbuiltFirmware();
}
void usb_send_start_rohan(usb_utr_t* /*ptr*/, uint16_t /*pipe*/, uint8_t const* /*data*/, int32_t /*size*/) {
	unbuiltFirmware();
}
uint16_t g_usb_usbmode = 0;
uint16_t g_usb_peri_connected = 0;
uint16_t g_usb_cstd_suspend_mode = USB_NORMAL_MODE;
uint16_t g_usb_hmidi_tmp_ep_tbl[USB_NUM_USBIP][MAX_NUM_USB_MIDI_DEVICES][(USB_EPL * 2) + 1] = {};
usb_utr_t* g_p_usb_pipe[USB_MAX_PIPE_NO + 1U] = {};
}

namespace deluge::usb_audio {
uint8_t numInputs() {
	unbuiltFirmware();
}
uint8_t resolveInput(uint8_t /*input*/) {
	unbuiltFirmware();
}
bool multitrackActive() {
	return firmware_host::usbMultitrackSession();
}
bool receivingFromHost() {
	unbuiltFirmware();
}
bool sendingToHost() {
	unbuiltFirmware();
}
void startRender(bool /*routeTracks*/) {
	unbuiltFirmware();
}
std::span<StereoSample> trackBus(uint8_t /*bus*/, size_t /*numSamples*/) {
	unbuiltFirmware();
}
void sendToHost(std::span<const StereoSample> /*frames*/, int32_t const* /*txPosition*/, size_t /*renderOffset*/) {
	unbuiltFirmware();
}
void fillInputRing(uint32_t /*rxPosition*/, size_t /*numSamples*/, size_t /*txQueued*/) {
	unbuiltFirmware();
}
int32_t* getInputRingStart(uint8_t /*input*/) {
	unbuiltFirmware();
}
int32_t* getInputRingEnd(uint8_t /*input*/) {
	unbuiltFirmware();
}
int32_t* toInputRing(int32_t const* /*rxPosition*/, uint8_t /*input*/) {
	unbuiltFirmware();
}
bool directMonitoring = true;
OutputSource outputSource = OutputSource::MAIN_MIX;
bool routingToTrackBuses = false;
} // namespace deluge::usb_audio

// The encoders, whose file sets up their interrupts (hid/encoders.cpp). A test turns one by adding to its count, as the
// interrupt does, and the firmware reads the turn as on the device (interpretEncoders()). Their pins aren't polled.
namespace deluge::hid::encoders {
DetentedEncoder scrollY;
DetentedEncoder scrollX;
DetentedEncoder tempo;
DetentedEncoder select;
ContinuousEncoder mod0;
ContinuousEncoder mod1;
ContinuousEncoder& modEncoderAt(size_t i) {
	static ContinuousEncoder* const table[] = {&mod0, &mod1};
	return *table[i];
}
// As on the device. The scheduler's clock stands still (unbuilt_scheduler.cpp), so no turn is accelerated.
int32_t ContinuousEncoder::scaledOffset(int8_t offset) {
	return acceleration_.scaledOffset(offset, getSystemTime(), kGoldEncoderAcceleration,
	                                  FlashStorage::gold_encoder_multiplier);
}
void poll_encoder_pins() {
}
} // namespace deluge::hid::encoders
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,cppcoreguidelines-avoid-non-const-global-variables)
// NOLINTEND(readability-identifier-naming)
