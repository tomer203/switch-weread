#pragma once
#include <SDL.h>
#include <jansson.h>
#include <atomic>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace weread {
struct IVoiceConfig {
    std::string provider = "auto";
    std::string baseUrl = "https://api.minimax.cn/v1", apiKey;
    std::string model = "speech-2.8-turbo", voice = "audiobook_male_1";
};
bool miniMaxVoice(const IVoiceConfig& config);
IVoiceConfig readVoiceConfig(const std::string& path);
std::string speechEndpoint(const IVoiceConfig& config);
std::string speechPayload(const IVoiceConfig& config, const std::string& text, double speed);
bool retrySpeechAsWav(long status, const std::string& response);
std::string decodeVoiceAudio(const std::string& response, bool wav);
std::string decodeSpeech(const std::string& response);
struct ISpeechCue { double beginMs, endMs; size_t begin, end; };
struct ISpeechAudio { std::string pcm; std::vector<ISpeechCue> cues; };
std::vector<ISpeechCue> speechCues(const std::string& subtitles, const std::string& text);
class SpeechPlayer {
public:
    ~SpeechPlayer();
    bool start(const IVoiceConfig& config, const std::string& text, double speed, const std::string& key);
    void prefetch(const IVoiceConfig& config, const std::string& text, double speed, const std::string& key);
    bool canPrefetch() const { return !_pending.valid() && _readyKey.empty(); }
    std::pair<size_t, size_t> range() const;
    void play(const std::string& pcm);
    void play(ISpeechAudio audio);
    void setSpeed(double speed);
    double appliedSpeed() const { return _appliedSpeed; }
    bool hasTimings() const { return !_source.cues.empty(); }
    void update();
    void pause(bool paused);
    void stop();
    bool waiting() const { return !_playing && _pending.valid(); }
    bool busy() const { return _pending.valid(); }
    bool finished() const;
private:
    SDL_AudioDeviceID _device = 0;
    bool _playing = false, _paused = true;
    std::shared_ptr<std::atomic<bool>> _cancel;
    std::future<ISpeechAudio> _pending;
    std::string _requested, _pendingKey, _readyKey;
    ISpeechAudio _ready;
    std::exception_ptr _readyError;
    std::vector<ISpeechCue> _cues;
    size_t _audioBytes = 0, _sourceAt = 0;
    double _speed = 1, _appliedSpeed = 1;
    ISpeechAudio _source;
    void queueNext();
};
}
