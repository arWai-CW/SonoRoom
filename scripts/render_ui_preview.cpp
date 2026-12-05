// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Headless renderer for the restyled dialogs: builds each dialog offscreen,
// snapshots it to a PNG, and exits. Never shows a window.
//
// Usage: render_ui_preview <outdir> [views...]
//   views: sampleedit | soundboardedit | sampleedit_dark (default: all)

#include <JuceHeader.h>

#include "../Source/SampleEditView.h"
#include "../Source/SoundboardEditView.h"

static void renderToFile(Component& comp, int width, int height, const File& file)
{
    comp.setSize(width, height);
    auto image = comp.createComponentSnapshot(comp.getLocalBounds(), true, 2.0f);
    PNGImageFormat png;
    file.deleteFile();
    FileOutputStream out(file);
    if (out.openedOk()) {
        png.writeImageToStream(image, out);
        std::cout << "wrote " << file.getFullPathName() << std::endl;
    } else {
        std::cerr << "failed to write " << file.getFullPathName() << std::endl;
    }
}

static void performRender(const String& outDirPath, const StringArray& views)
{
    File outDir(outDirPath);
    outDir.createDirectory();

    // A sample that exercises edit mode: name, colour, hotkey, loop.
    SoundSample sample("Synth Hit", URL(File("/tmp/samples/synth_hit.wav")));
    sample.setButtonColour(SoundboardButtonColors::BLUE);
    sample.setHotkeyCode(KeyPress('q').getKeyCode());
    sample.setEndPlaybackBehaviour(SoundSample::EndPlaybackBehaviour::LOOP_AT_END);
    sample.setGain(1.4f);

    auto nullCallback = [](SampleEditView&) {};

    if (views.contains("sampleedit")) {
        SampleEditView view(nullCallback, nullCallback, &sample, nullptr);
        view.setEditMode(true);
        renderToFile(view, (int)SampleEditView::DEFAULT_VIEW_WIDTH,
                     (int)SampleEditView::DEFAULT_VIEW_HEIGHT,
                     outDir.getChildFile("sampleedit.png"));
    }

    if (views.contains("sampleedit_create")) {
        SampleEditView view(nullCallback, nullCallback, nullptr, nullptr);
        renderToFile(view, (int)SampleEditView::DEFAULT_VIEW_WIDTH,
                     (int)SampleEditView::DEFAULT_VIEW_HEIGHT,
                     outDir.getChildFile("sampleedit_create.png"));
    }

    if (views.contains("soundboardedit")) {
        Soundboard board("Live FX");
        SoundboardEditView view([](String) {}, &board);
        renderToFile(view, (int)SoundboardEditView::DEFAULT_VIEW_WIDTH,
                     (int)SoundboardEditView::DEFAULT_VIEW_HEIGHT,
                     outDir.getChildFile("soundboardedit.png"));
    }

    if (views.contains("soundboardedit_create")) {
        SoundboardEditView view([](String) {}, nullptr);
        renderToFile(view, (int)SoundboardEditView::DEFAULT_VIEW_WIDTH,
                     (int)SoundboardEditView::DEFAULT_VIEW_HEIGHT,
                     outDir.getChildFile("soundboardedit_create.png"));
    }
}

int main(int argc, char* argv[])
{
    StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(argv[i]);

    String outDir = args.isEmpty() ? "/tmp/sonoroom-ui-preview" : args[0];
    StringArray views;
    if (args.size() > 1)
        views.addTokens(args[1], ",", "");
    else
        views.addArray({ "sampleedit", "sampleedit_create", "soundboardedit", "soundboardedit_create" });

    // MessageManager is required for component creation; we never start the
    // event loop since rendering is synchronous.
    ScopedJuceInitialiser_GUI juceInitialiser;
    performRender(outDir, views);
    return 0;
}
