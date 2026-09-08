#include "voice.hpp"
#include <cassert>
#include <stdexcept>
#include <thread>
int main() {
    using namespace weread;
    IVoiceConfig config; config.apiKey = "test-only";
    assert(speechEndpoint(config) == "https://api.minimax.cn/v1/t2a_v2");
    for (const auto* url : {"http://example.com/v1", "https://key@example.com/v1", "https://example.com/v1?key=x", "https://example.com/\r\nx"}) {
        config.baseUrl = url; bool rejected = false;
        try { speechEndpoint(config); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
    }
    config = {}; config.apiKey = "test-only";
    auto* body = json_loads(speechPayload(config, "中文朗读", 1.25).c_str(), 0, nullptr);
    assert(json_number_value(json_object_get(json_object_get(body,"voice_setting"),"speed")) == 1.25);
    assert(json_integer_value(json_object_get(json_object_get(body,"audio_setting"),"sample_rate")) == 24000);
    json_decref(body);
    assert(decodeSpeech(R"({"base_resp":{"status_code":0},"extra_info":{"audio_format":"pcm","audio_sample_rate":24000,"audio_channel":1},"data":{"audio":"0000ff7f"}})") == std::string("\0\0\xff\x7f",4));
    for (const auto* response : {"{}", R"({"base_resp":{"status_code":1004}})", R"({"base_resp":{"status_code":0},"extra_info":{"audio_format":"mp3"},"data":{"audio":"0000"}})", R"({"base_resp":{"status_code":0},"extra_info":{"audio_format":"pcm","audio_sample_rate":24000,"audio_channel":1},"data":{"audio":"zzzz"}})"}) {
        bool rejected = false; try { decodeSpeech(response); } catch (const std::runtime_error&) { rejected = true; } assert(rejected);
    }
    const auto cues = speechCues(R"([{"text_begin":0,"text_end":2,"time_begin":0,"time_end":500},{"text_begin":2,"text_end":3,"time_begin":500,"time_end":900}])", "中文A");
    assert(cues.size() == 2 && cues[0].begin == 0 && cues[0].end == 6 && cues[1].begin == 6 && cues[1].end == 7);
    bool badCue = false;
    try { speechCues(R"([{"text_begin":0,"text_end":99,"time_begin":0,"time_end":500}])", "短句"); } catch (const std::runtime_error&) { badCue = true; }
    assert(badCue);
    config.provider = "openai"; config.baseUrl = "https://voice.example/v1";
    assert(!miniMaxVoice(config) && speechEndpoint(config) == "https://voice.example/v1/audio/speech");
    body = json_loads(speechPayload(config, "hello", 1).c_str(), 0, nullptr);
    assert(json_string_value(json_object_get(body, "input")) && !json_object_get(body, "text")); json_decref(body);
    config.provider = "auto"; assert(!miniMaxVoice(config));
    config.baseUrl = "https://minimax.cn.evil.example/v1"; assert(!miniMaxVoice(config));
    config.baseUrl = "https://api.minimax.cn/v1"; assert(miniMaxVoice(config));
    assert(retrySpeechAsWav(400, "unsupported response_format pcm"));
    assert(!retrySpeechAsWav(401, "pcm") && !retrySpeechAsWav(429, "pcm") && !retrySpeechAsWav(500, "pcm"));
    bool compressed = false; try { decodeVoiceAudio("ID3x", false); } catch (const std::runtime_error&) { compressed = true; } assert(compressed);
    assert(decodeVoiceAudio(std::string(4, '\0'), false).size() == 4);
    std::string wav = "RIFF";
    const auto number = [&](unsigned v, int n) { for (int i=0;i<n;++i) wav += char((v >> (i*8)) & 255); };
    number(40,4); wav += "WAVEfmt "; number(16,4); number(1,2); number(1,2); number(24000,4); number(48000,4); number(2,2); number(16,2); wav += "data"; number(4,4); number(0,4);
    assert(decodeVoiceAudio(wav, true).size() == 4);
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    {
        SpeechPlayer player; player.pause(true); player.play(std::string(4800, '\0'));
        assert(!player.finished());
        std::this_thread::sleep_for(std::chrono::milliseconds(150)); assert(!player.finished());
        player.pause(false);
        for (int i=0; i<50 && !player.finished(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(player.finished()); player.stop(); assert(!player.finished());
    }
    {
        SpeechPlayer player;
        ISpeechAudio audio{std::string(48000, '\0'), {{0, 500, 0, 3}, {500, 1000, 3, 6}}};
        player.pause(true); player.play(std::move(audio)); player.setSpeed(2);
        assert(player.appliedSpeed() == 1); // The queued sentence must not be interrupted.
        player.pause(false);
        for (int i=0;i<200 && !player.finished();++i) { player.update(); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
        assert(player.finished() && player.appliedSpeed() == 2);
    }
    SDL_Quit();
}
