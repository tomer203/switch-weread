#include "voice.hpp"
#include <curl/curl.h>
#include "sonic.h"
#include <cstring>
#include <cmath>
#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace weread {
using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
static constexpr size_t MaxAudio = 16 * 1024 * 1024;
static std::string dump(json_t* value) {
    std::unique_ptr<char, decltype(&free)> output(json_dumps(value, JSON_COMPACT), free);
    if (!output) throw std::runtime_error("语音请求编码失败");
    return output.get();
}
bool miniMaxVoice(const IVoiceConfig& config) {
    if (config.provider == "minimax") return true;
    if (config.provider == "openai") return false;
    if (config.provider != "auto") throw std::runtime_error("语音 provider 仅支持 auto、minimax、openai");
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> url(curl_url(), curl_url_cleanup);
    if (!url || curl_url_set(url.get(), CURLUPART_URL, config.baseUrl.c_str(), 0) != CURLUE_OK) throw std::runtime_error("语音地址无效");
    char* value = nullptr;
    if (curl_url_get(url.get(), CURLUPART_HOST, &value, 0) != CURLUE_OK) throw std::runtime_error("语音地址无效");
    std::unique_ptr<char, decltype(&curl_free)> owned(value, curl_free);
    std::string host(value); std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return std::tolower(c); });
    for (const std::string domain : {"minimax.cn", "minimaxi.com", "minimax.io"})
        if (host == domain || (host.size() > domain.size() && host.compare(host.size() - domain.size() - 1, domain.size() + 1, "." + domain) == 0)) return true;
    return false;
}
std::string speechEndpoint(const IVoiceConfig& config) {
    const auto& url = config.baseUrl;
    if (url.rfind("https://", 0) != 0 || url.size() > 2048 || url.find_first_of("\r\n\t @?#") != std::string::npos)
        throw std::runtime_error("语音 Base URL 必须是有效的 HTTPS 地址");
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), curl_url_cleanup);
    if (!parsed || curl_url_set(parsed.get(), CURLUPART_URL, url.c_str(), 0) != CURLUE_OK)
        throw std::runtime_error("语音 Base URL 无效");
    if (config.apiKey.empty() || config.apiKey.size() > 4096 || config.apiKey.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error("请在 credentials.json 配置语音服务 API key");
    return url.substr(0, url.find_last_not_of('/') + 1) + (miniMaxVoice(config) ? "/t2a_v2" : "/audio/speech");
}
IVoiceConfig readVoiceConfig(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("请先配置 SD 卡上的 credentials.json");
    input.seekg(0, std::ios::end); const auto size = input.tellg();
    if (size <= 0 || size > 16384) throw std::runtime_error("语音配置文件无效");
    input.seekg(0); const std::string text(std::istreambuf_iterator<char>(input), {});
    Json root(json_loadb(text.data(), text.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    if (!json_is_object(root.get())) throw std::runtime_error("语音配置必须是 JSON 对象");
    IVoiceConfig config;
    for (const auto& pair : {std::pair{"provider", &config.provider}, {"base_url", &config.baseUrl}, {"api_key", &config.apiKey}, {"model", &config.model}, {"voice_id", &config.voice}}) {
        auto* value = json_object_get(root.get(), pair.first);
        if (!value) continue;
        const char* s = json_string_value(value);
        if (!s || std::string(s).size() != json_string_length(value)) throw std::runtime_error("语音配置字段无效");
        *pair.second = s;
    }
    if (!miniMaxVoice(config)) {
        if (!json_object_get(root.get(), "model")) config.model = "tts-1";
        if (!json_object_get(root.get(), "voice_id")) config.voice = "alloy";
    }
    speechEndpoint(config);
    return config;
}
std::string speechPayload(const IVoiceConfig& config, const std::string& text, double speed) {
    if (text.empty() || text.size() > 12000 || config.model.empty() || config.model.size() > 128 ||
        config.voice.empty() || config.voice.size() > 128 || !std::isfinite(speed) || speed < .5 || speed > 2)
        throw std::runtime_error("语音模型、音色或朗读参数无效");
    if (!miniMaxVoice(config)) {
        const auto characters = std::count_if(text.begin(), text.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; });
        if (characters > 4096) throw std::runtime_error("本页文本超过语音接口限制");
        Json body(json_pack("{s:s,s:s,s:s,s:s}", "model", config.model.c_str(), "input", text.c_str(), "voice", config.voice.c_str(), "response_format", "pcm"), json_decref);
        if (!body) throw std::runtime_error("语音文本无效");
        return dump(body.get());
    }
    Json body(json_pack("{s:s,s:s,s:b,s:s,s:{s:s,s:f,s:f,s:i},s:{s:i,s:s,s:i}}",
        "model", config.model.c_str(), "text", text.c_str(), "stream", 0, "output_format", "hex",
        "voice_setting", "voice_id", config.voice.c_str(), "speed", speed, "vol", 1., "pitch", 0,
        "audio_setting", "sample_rate", 24000, "format", "pcm", "channel", 1), json_decref);
    if (!body) throw std::runtime_error("语音文本无效");
    json_object_set_new(body.get(), "subtitle_enable", json_true());
    return dump(body.get());
}
std::string decodeSpeech(const std::string& response) {
    if (response.size() > MaxAudio * 2 + 65536) throw std::runtime_error("语音响应过大");
    Json body(json_loadb(response.data(), response.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    auto* code = json_object_get(json_object_get(body.get(), "base_resp"), "status_code");
    if (!json_is_integer(code)) throw std::runtime_error("语音服务返回格式无效");
    if (json_integer_value(code) != 0) throw std::runtime_error("MiniMax 语音请求失败，错误码 " + std::to_string(json_integer_value(code)));
    auto* info = json_object_get(body.get(), "extra_info");
    const char* format = json_string_value(json_object_get(info, "audio_format"));
    if (!format || std::string(format) != "pcm" || json_integer_value(json_object_get(info, "audio_sample_rate")) != 24000 || json_integer_value(json_object_get(info, "audio_channel")) != 1)
        throw std::runtime_error("语音服务未返回 24 kHz 单声道 PCM");
    auto* data = json_object_get(json_object_get(body.get(), "data"), "audio");
    const char* hex = json_string_value(data); const auto length = json_string_length(data);
    if (!hex || !length || length % 4 || length / 2 > MaxAudio) throw std::runtime_error("语音 PCM 数据无效");
    const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::string pcm(length / 2, '\0');
    for (size_t i = 0; i < length; i += 2) {
        const int a = digit(hex[i]), b = digit(hex[i + 1]);
        if (a < 0 || b < 0) throw std::runtime_error("语音编码无效");
        pcm[i / 2] = static_cast<char>(a * 16 + b);
    }
    return pcm;
}
bool retrySpeechAsWav(long status, const std::string& response) {
    if (status != 400 && status != 415 && status != 422) return false;
    std::string text = response; std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text.find("pcm") != std::string::npos || text.find("response_format") != std::string::npos;
}
std::string decodeVoiceAudio(const std::string& response, bool wav) {
    if (response.empty() || response.size() > MaxAudio) throw std::runtime_error("语音音频大小无效");
    if (!wav && response.rfind("RIFF", 0) != 0) {
        if (response.rfind("ID3", 0) == 0 || response.rfind("OggS", 0) == 0 || response.rfind("fLaC", 0) == 0)
            throw std::runtime_error("语音服务返回了压缩音频，请使用支持 PCM 或 WAV 的接口");
        Json json(json_loadb(response.data(), response.size(), 0, nullptr), json_decref);
        if (json || response.size() % 2) throw std::runtime_error("语音服务未返回 PCM 音频");
        return response;
    }
    SDL_AudioSpec spec{}; Uint8* bytes = nullptr; Uint32 size = 0;
    if (!SDL_LoadWAV_RW(SDL_RWFromConstMem(response.data(), response.size()), 1, &spec, &bytes, &size)) throw std::runtime_error("语音 WAV 格式无效");
    std::unique_ptr<Uint8, decltype(&SDL_FreeWAV)> owned(bytes, SDL_FreeWAV);
    SDL_AudioCVT cvt{};
    if (spec.freq < 8000 || spec.freq > 192000 || spec.channels < 1 || spec.channels > 8 ||
        SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16LSB, 1, 24000) < 0 ||
        cvt.len_mult <= 0 || size > MaxAudio / cvt.len_mult) throw std::runtime_error("语音 WAV 参数无效");
    std::string pcm(size_t(size) * cvt.len_mult, '\0'); std::memcpy(pcm.data(), bytes, size);
    cvt.buf = reinterpret_cast<Uint8*>(pcm.data()); cvt.len = size;
    if (SDL_ConvertAudio(&cvt) < 0) throw std::runtime_error("语音 WAV 转换失败");
    pcm.resize(cvt.len_cvt);
    if (pcm.empty() || pcm.size() % 2) throw std::runtime_error("语音 WAV 数据无效");
    return pcm;
}
std::vector<ISpeechCue> speechCues(const std::string& subtitles, const std::string& text) {
    Json root(json_loadb(subtitles.data(), subtitles.size(), JSON_REJECT_DUPLICATES, nullptr), json_decref);
    if (!json_is_array(root.get()) || json_array_size(root.get()) > 10000) throw std::runtime_error("朗读字幕无效");
    std::vector<size_t> offsets;
    for (size_t i = 0; i < text.size(); ++i) if ((static_cast<unsigned char>(text[i]) & 0xc0) != 0x80) offsets.push_back(i);
    offsets.push_back(text.size());
    std::vector<ISpeechCue> cues;
    for (size_t i = 0; i < json_array_size(root.get()); ++i) {
        auto* row = json_array_get(root.get(), i);
        auto* a = json_object_get(row, "text_begin"); auto* b = json_object_get(row, "text_end");
        auto* t = json_object_get(row, "time_begin"); auto* u = json_object_get(row, "time_end");
        const auto begin = json_integer_value(a), end = json_integer_value(b);
        const auto beginMs = json_number_value(t), endMs = json_number_value(u);
        if (!json_is_integer(a) || !json_is_integer(b) || begin < 0 || end <= begin || size_t(end) >= offsets.size() ||
            !json_is_number(t) || !json_is_number(u) || !std::isfinite(beginMs) || !std::isfinite(endMs) || beginMs < 0 || endMs <= beginMs || endMs > MaxAudio / 48.)
            throw std::runtime_error("朗读字幕时间或位置无效");
        cues.push_back({beginMs, endMs, offsets[begin], offsets[end]});
    }
    return cues;
}
static ISpeechAudio synthesize(const IVoiceConfig& config, const std::string& text, double speed, std::atomic<bool>& cancel) {
    const auto endpoint = speechEndpoint(config);
    auto payload = speechPayload(config, text, speed);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error("语音网络初始化失败");
    curl_slist* list = nullptr;
    list = curl_slist_append(list, "Content-Type: application/json");
    list = curl_slist_append(list, ("Authorization: Bearer " + config.apiKey).c_str());
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(list, curl_slist_free_all);
    std::string response;
    curl_easy_setopt(curl.get(), CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(payload.size()));
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &cancel);
    curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, +[](void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return static_cast<std::atomic<bool>*>(data)->load() ? 1 : 0; });
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, +[](char* data, size_t size, size_t count, void* out) -> size_t {
        auto& text = *static_cast<std::string*>(out);
        if (size && count > (MaxAudio * 2 + 65536 - text.size()) / size) return 0;
        const auto bytes = size * count;
        try { text.append(data, bytes); } catch (...) { return 0; }
        return bytes;
    });
    const auto result = curl_easy_perform(curl.get());
    if (result != CURLE_OK) throw std::runtime_error("语音网络请求失败或已取消（" + std::to_string(result) + "）");
    long status = 0; curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    bool wav = false;
    if (!miniMaxVoice(config) && retrySpeechAsWav(status, response)) {
        Json body(json_loadb(payload.data(), payload.size(), 0, nullptr), json_decref);
        json_object_set_new(body.get(), "response_format", json_string("wav")); payload = dump(body.get());
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, payload.c_str());
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(payload.size()));
        response.clear();
        if (curl_easy_perform(curl.get()) != CURLE_OK) throw std::runtime_error("语音 WAV 请求失败");
        curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status); wav = true;
    }
    if (status != 200) throw std::runtime_error("语音服务返回 HTTP " + std::to_string(status));
    if (!miniMaxVoice(config)) {
        char* contentType = nullptr; curl_easy_getinfo(curl.get(), CURLINFO_CONTENT_TYPE, &contentType);
        if (contentType && (std::string(contentType).find("json") != std::string::npos || std::string(contentType).rfind("text/", 0) == 0 || std::string(contentType).find("mpeg") != std::string::npos || std::string(contentType).find("ogg") != std::string::npos || std::string(contentType).find("aac") != std::string::npos || std::string(contentType).find("flac") != std::string::npos)) throw std::runtime_error("语音服务未返回支持的 PCM/WAV 音频");
        return {decodeVoiceAudio(response, wav), {}};
    }
    ISpeechAudio audio{decodeSpeech(response), {}};
    Json body(json_loadb(response.data(), response.size(), 0, nullptr), json_decref);
    const char* subtitle = json_string_value(json_object_get(json_object_get(body.get(), "data"), "subtitle_file"));
    if (!subtitle || std::string(subtitle).rfind("https://", 0) != 0) return audio;
    const std::string subtitleUrl(subtitle);
    // Signed subtitle URLs are fetched without the provider key or account cookies.
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, nullptr);
    curl_easy_setopt(curl.get(), CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_URL, subtitleUrl.c_str());
    response.clear();
    if (curl_easy_perform(curl.get()) != CURLE_OK) return audio;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    if (status != 200) return audio;
    try { audio.cues = speechCues(response, text); } catch (const std::runtime_error&) { /* Audio remains usable without subtitles. */ }
    return audio;
}
SpeechPlayer::~SpeechPlayer() {
    stop();
    if (_pending.valid()) { try { _pending.get(); } catch (...) {} }
    if (_device) SDL_CloseAudioDevice(_device);
}
bool SpeechPlayer::start(const IVoiceConfig& config, const std::string& text, double speed, const std::string& key) {
    setSpeed(speed);
    if (_requested != key) { if (_device) SDL_ClearQueuedAudio(_device); _playing = false; _cues.clear(); }
    _requested = key;
    if (_readyKey == key) {
        _readyKey.clear();
        if (_readyError) { auto error = _readyError; _readyError = {}; std::rethrow_exception(error); }
        play(std::move(_ready)); _ready = {}; return true;
    }
    if (busy()) { if (_pendingKey != key) { *_cancel = true; return false; } return true; }
    _readyKey.clear(); _ready = {}; _readyError = {};
    prefetch(config, text, speed, key); return true;
}
void SpeechPlayer::prefetch(const IVoiceConfig& config, const std::string& text, double speed, const std::string& key) {
    (void)speed;
    if (!canPrefetch()) return;
    _pendingKey = key; _cancel = std::make_shared<std::atomic<bool>>(false);
    _pending = std::async(std::launch::async, [config, text, cancel = _cancel] { return synthesize(config, text, 1., *cancel); });
}
void SpeechPlayer::setSpeed(double speed) {
    if (!std::isfinite(speed) || speed < .5 || speed > 2) throw std::runtime_error("语速无效");
    _speed = speed;
}
void SpeechPlayer::play(const std::string& pcm) { play(ISpeechAudio{pcm, {}}); }
void SpeechPlayer::play(ISpeechAudio audio) {
    const auto& pcm = audio.pcm;
    if (pcm.empty() || pcm.size() % 2 || pcm.size() > MaxAudio) throw std::runtime_error("语音 PCM 数据无效");
    if (!_device) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO)) throw std::runtime_error("无法初始化音频");
        SDL_AudioSpec desired{}; desired.freq = 24000; desired.format = AUDIO_S16LSB; desired.channels = 1; desired.samples = 1024;
        _device = SDL_OpenAudioDevice(nullptr, 0, &desired, nullptr, 0);
        if (!_device) throw std::runtime_error("无法打开音频设备");
    }
    SDL_ClearQueuedAudio(_device);
    _source = std::move(audio); _sourceAt = 0; _audioBytes = 0; _cues.clear(); _playing = true;
    queueNext(); SDL_PauseAudioDevice(_device, _paused ? 1 : 0);
}
void SpeechPlayer::queueNext() {
    if (_sourceAt >= _source.pcm.size()) return;
    size_t end = _source.pcm.size();
    for (const auto& cue : _source.cues) {
        const auto boundary = std::min(_source.pcm.size(), size_t(cue.endMs * 24) * 2);
        if (boundary > _sourceAt) { end = boundary; break; }
    }
    // Without timestamps, use short audio blocks; never invent text alignment.
    if (_source.cues.empty()) end = std::min(end, _sourceAt + 24000);
    std::vector<short> samples((end - _sourceAt) / 2);
    for (size_t i = 0; i < samples.size(); ++i) samples[i] = short(static_cast<unsigned char>(_source.pcm[_sourceAt + i * 2]) | (static_cast<unsigned char>(_source.pcm[_sourceAt + i * 2 + 1]) << 8));
    std::unique_ptr<sonicStreamStruct, decltype(&sonicDestroyStream)> stream(sonicCreateStream(24000, 1), sonicDestroyStream);
    if (!stream) throw std::runtime_error("变速播放初始化失败");
    sonicSetSpeed(stream.get(), _speed);
    if (!sonicWriteShortToStream(stream.get(), samples.data(), samples.size()) || !sonicFlushStream(stream.get())) throw std::runtime_error("变速播放失败");
    const auto count = sonicSamplesAvailable(stream.get());
    if (!count) { _sourceAt = end; return; }
    if (count < 0 || size_t(count) > MaxAudio) throw std::runtime_error("变速音频无效");
    samples.resize(count); sonicReadShortFromStream(stream.get(), samples.data(), count);
    std::string output(size_t(count) * 2, '\0');
    for (size_t i = 0; i < samples.size(); ++i) { output[i * 2] = char(samples[i] & 255); output[i * 2 + 1] = char((static_cast<unsigned short>(samples[i]) >> 8) & 255); }
    const double sourceBegin = _sourceAt / 48., sourceEnd = end / 48.;
    const double scale = output.size() / double(end - _sourceAt);
    for (const auto& cue : _source.cues) if (cue.beginMs < sourceEnd && cue.endMs > sourceBegin)
        _cues.push_back({_audioBytes / 48. + (std::max(cue.beginMs, sourceBegin) - sourceBegin) * scale,
            _audioBytes / 48. + (std::min(cue.endMs, sourceEnd) - sourceBegin) * scale, cue.begin, cue.end});
    if (SDL_QueueAudio(_device, output.data(), output.size())) throw std::runtime_error("无法播放语音");
    _audioBytes += output.size(); _sourceAt = end; _appliedSpeed = _speed;
}
void SpeechPlayer::update() {
    if (_playing && !_paused && _device && SDL_GetQueuedAudioSize(_device) < 4800) queueNext();
    if (!_pending.valid() || _pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        auto audio = _pending.get();
        if (_cancel->load()) return;
        if (_pendingKey == _requested) { play(std::move(audio)); }
        else { _ready = std::move(audio); _readyKey = _pendingKey; }
    } catch (...) {
        if (_cancel->load()) return;
        if (_pendingKey == _requested) throw;
        _readyKey = _pendingKey; _readyError = std::current_exception();
    }
}
std::pair<size_t, size_t> SpeechPlayer::range() const {
    if (!_playing || !_device) return {};
    const double ms = (_audioBytes - std::min(_audioBytes, size_t(SDL_GetQueuedAudioSize(_device)))) / 48.;
    for (const auto& cue : _cues) if (ms >= cue.beginMs && ms < cue.endMs) return {cue.begin, cue.end};
    return {};
}
void SpeechPlayer::pause(bool paused) { _paused = paused; if (_device) SDL_PauseAudioDevice(_device, paused ? 1 : 0); }
void SpeechPlayer::stop() { if (_cancel) *_cancel = true; if (_device) SDL_ClearQueuedAudio(_device); _playing = false; _requested.clear(); _readyKey.clear(); _ready = {}; _readyError = {}; _cues.clear(); _source = {}; _sourceAt = 0; }
bool SpeechPlayer::finished() const { return _playing && _device && _sourceAt == _source.pcm.size() && SDL_GetQueuedAudioSize(_device) == 0; }
}
