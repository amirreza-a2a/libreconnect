#pragma once

#include <QString>

namespace LibreConnect {

enum class VoiceEnhanceMode : int {
    Off = 0,
    Clear = 1,
    Studio = 2
};

enum class StudioBackend : int {
    None = 0,
    SpectralAfftdn = 1,
    NeuralArnndn = 2,
    DeepFilterLadspa = 3
};

struct AudioFilterOptions {
    VoiceEnhanceMode mode = VoiceEnhanceMode::Off;
    QString rnnModelPath;
    QString deepFilterLadspaPath;
    bool allowArnndn = true;
    bool allowLadspa = false;
    bool skipDenoiserStage = false;
    bool forExport = false;
};

struct AudioFilterResult {
    QString filterExpression;
    StudioBackend activeBackend = StudioBackend::None;
};

VoiceEnhanceMode clampVoiceEnhanceMode(int raw);
QString escapeAvFilterPath(const QString &nativePath);
bool isValidRnnoiseModelFile(const QString &path);
QString ensureBundledRnnoiseModel(const QString &overrideTargetDir = QString());
AudioFilterResult buildVoiceFilterChain(const AudioFilterOptions &opts);
bool isMpvAudioFilterRuntimeError(const QString &prefix, const QString &level, const QString &text);
bool probeFfmpegFilter(const QString &ffmpegExecutable, const QString &filterName);

} // namespace LibreConnect
