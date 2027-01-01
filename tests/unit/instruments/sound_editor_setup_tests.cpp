// The sound editor opened on a menu item for a sound (SoundEditor::setup()), as a shortcut or a menu opens it: the item
// is shown or refused by what the sound it's opened for has, not by what was edited before.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/envelope/settings.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "instruments.h"

// The envelopes' menu items (menus.cpp).
namespace deluge::gui {
extern menu_item::envelope::Follow env1FollowMenu;
} // namespace deluge::gui

namespace {
// The song's synth and its kit's drum, each edited in the clip view as entering its clip edits it.
class Editing {
public:
	Instruments world;

	Editing() { world.kit->selectedDrum = world.drum; }
	~Editing() {
		soundEditor.currentSound = nullptr;
		soundEditor.currentModControllable = nullptr;
		soundEditor.currentParamManager = nullptr;
		soundEditor.currentArpSettings = nullptr;
		// The clip view has a clip shown, as it always has, while its mod controls are let go.
		world.song->setCurrentClip(world.synth_clip);
		view.setActiveModControllableTimelineCounter(nullptr);
		world.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	Editing(const Editing&) = delete;
	Editing& operator=(const Editing&) = delete;
	Editing(Editing&&) = delete;
	Editing& operator=(Editing&&) = delete;

	// Opens the sound editor on the menu item for the clip's sound (the kit's drum for the kit's clip), returning
	// whether it's shown.
	bool open(Clip* clip, deluge::gui::MenuItem* menu) const {
		firmware_host::showNoUI();
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		world.kit_clip->affectEntire = false;
		world.song->setCurrentClip(clip);
		view.setActiveModControllableTimelineCounter(clip);
		return soundEditor.setup(clip, menu, 0);
	}
};
} // namespace

TEST_GROUP(SoundEditorSetupTests){};

// An envelope's follow menu, shown only for an envelope in MPE mode, is refused for a drum whose envelope isn't, though
// the synth edited before has its envelope in MPE mode.
TEST(SoundEditorSetupTests, AnEnvelopesFollowMenuIsShownByTheEnvelopeOfTheSoundItsOpenedFor) {
	Editing editing;
	editing.world.synth->envelopeConfig[0].mode = deluge::modulation::EnvelopeMode::MPE;
	CHECK(editing.open(editing.world.synth_clip, &deluge::gui::env1FollowMenu));
	CHECK_FALSE(editing.open(editing.world.kit_clip, &deluge::gui::env1FollowMenu));
}
