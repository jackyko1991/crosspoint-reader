#pragma once

class GfxRenderer;

// Developer calibration screens, labelled so the best option can be picked by
// eye on the real panel. Caller holds RenderLock. Serial commands:
//   CMD:CALIBRATE        cover image options, gray pushed with the text waveform
//   CMD:CALIBRATE Q      cover image options, quality waveform
//   CMD:CALIBRATE TEXT   Chinese text options, text waveform
//   CMD:CALIBRATE TEXT Q Chinese text options, quality waveform
void runDisplayCalibration(GfxRenderer& renderer, bool textPage, bool quality);
