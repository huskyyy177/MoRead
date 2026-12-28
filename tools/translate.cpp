// Short-lived CPU translation worker. Only a direction is passed on the command
// line. Selected text and translations travel through the two private pipes.
#include <ctranslate2/translator.h>
#include <sentencepiece_processor.h>
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc != 2) return 2;
    const std::string direction(argv[1]);
    if (direction != "zh_en" && direction != "en_zh") return 2;
    try {
        sentencepiece::SentencePieceProcessor splitter;
        if (!splitter.Load(direction + "/sentencepiece.model").ok()) return 3;
        ctranslate2::ReplicaPoolConfig cpu;
        cpu.num_threads_per_replica = 2;
        ctranslate2::Translator model(direction + "/model", ctranslate2::Device::CPU,
                                     ctranslate2::ComputeType::INT8, {0}, false, cpu);
        using Sentence = std::vector<std::string>;
        std::vector<Sentence> batch;
        size_t bytes = 0, total = 0, longest = 0;
        // Keep nearby translations in source order. Bound padded tokens and
        // beam memory even for selections containing many very short lines.
        auto flush = [&]() -> int {
            if (batch.empty()) return 0;
            ctranslate2::TranslationOptions options;
            options.beam_size = 3;
            options.max_input_length = 0;
            options.no_repeat_ngram_size = 5;
            options.max_decoding_length = std::clamp<size_t>(longest * 4 + 32, 64, 512);
            options.replace_unknowns = true;
            const auto result = model.translate_batch(batch, options);
            if (result.size() != batch.size()) return 6;
            for (const auto &item : result) {
                if (item.hypotheses.empty()) return 6;
                const auto &pieces = item.hypotheses.front();
                if (pieces.empty() || pieces.size() >= options.max_decoding_length) return 7;
                std::string text;
                // OPUS target tokens can be absent from the source tokenizer.
                for (const auto &piece : pieces) text += piece;
                for (auto pos = text.find("\xe2\x96\x81"); pos != std::string::npos; pos = text.find("\xe2\x96\x81", pos + 1))
                    text.replace(pos, 3, " ");
                if (!text.empty() && text.front() == ' ') text.erase(0, 1);
                if (text.empty() || (total += text.size()) > 131072) return 8;
                std::replace(text.begin(), text.end(), '\n', ' ');
                std::cout << text << '\n';
            }
            std::cout.flush();
            batch.clear();
            longest = 0;
            return 0;
        };
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.empty()) continue;
            if (line.size() > 1024 || (bytes += line.size()) > 16384) return 4;
            Sentence tokens;
            if (!splitter.Encode(line, &tokens).ok() || tokens.empty()) return 5;
            if (batch.size() >= 4 || (batch.size()+1) * std::max(longest, tokens.size()) > 512) {
                if (auto error = flush()) return error;
            }
            longest = std::max(longest, tokens.size());
            batch.push_back(std::move(tokens));
        }
        return bytes ? flush() : 9;
    } catch (const std::exception &) {
        return 10;
    }
}
