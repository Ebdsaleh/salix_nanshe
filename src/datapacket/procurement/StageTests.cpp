#include "Stage.h"

#include <iostream>
#include <utility>

namespace {
using namespace ap1;

void check(bool ok) {
    if (!ok) throw std::runtime_error("unexpected stage result");
}
template<class F> void refused(const std::string& reason, F&& f) {
    try { f(); }
    catch (const Error& error) {
        if (error.reason == reason) return;
        throw std::runtime_error("expected " + reason + ", got " + error.reason);
    }
    throw std::runtime_error("unexpected admission requiring " + reason);
}
Order manifest(const Snapshots& sources, const std::string& question) {
    Order order;
    order.binding.epoch[0] = 1;
    order.binding.conversation[0] = 2;
    order.binding.previousJournalPin = hash("");
    order.binding.message[0] = 3;
    order.binding.correlation = 4;
    order.binding.order[0] = 5;
    order.binding.questionBytes = static_cast<std::uint32_t>(question.size());
    order.binding.questionHash = hash(question);
    order.binding.profileHash = hash("selected");
    order.grant[0] = 6;
    for (const auto& data:sources) {
        Item item;
        item.id[0] = static_cast<std::uint8_t>(1 + order.items.size());
        item.format = "md";
        item.display = "never_visible_to_model.md";
        item.source = "private_" + std::to_string(item.id[0]);
        item.declaredSize = data.size();
        item.maxBytes = static_cast<std::uint32_t>(data.size());
        item.expectedHash = hash(data);
        order.items.push_back(item);
    }
    return order;
}

void boundary() {
    // "Q 1\n?\n" + "A1 4081\n" + bytes + LF is exactly 4096 bytes.
    for (std::size_t length : {4080,4081,4082}) {
        const Snapshots files{Bytes(length,'a')};
        const auto order = manifest(files,"?");
        if (length == 4082) refused("BUDGET",[&]{ compose(order,files,"?"); });
        else check(compose(order,files,"?").text.size() == length + 15);
    }
}

void modelInput() {
    const std::string question = "Name both markers";
    const Snapshots files{{'a','\r','\n','b'}, {0xc3,0xa9,'c','d'}};
    const auto order = manifest(files,question);
    const auto stage = compose(order,files,question);
    check(stage.text == "Q 17\nName both markers\nA1 4\na\r\nb\nA2 4\n\xc3\xa9" "cd\n");
    // Independent two-row LE map oracle, including raw byte offsets.
    Bytes map;
    for (std::uint8_t n = 0; n < 2; ++n) {
        const auto& item = order.items[n];
        map.insert(map.end(), item.id.begin(), item.id.end());
        map.insert(map.end(), {2,0,'A',static_cast<std::uint8_t>('1'+n)});
        const auto digest = hash(files[n]);
        map.insert(map.end(),digest.begin(),digest.end());
        map.insert(map.end(), {static_cast<std::uint8_t>(28 + 10*n),0,0,0,4,0,0,0});
    }
    check(stage.coverage == hash(map));
    auto changed = files;
    changed.front().front() ^= 1;
    refused("HASH",[&]{ compose(order,changed,question); });
    changed=files;
    changed.back().back() ^= 1;
    refused("HASH",[&]{ compose(order,changed,question); });
    changed=files;
    std::swap(changed[0],changed[1]);
    refused("HASH",[&]{ compose(order,changed,question); });
    changed.pop_back();
    refused("SET_INCOMPLETE",[&]{ compose(order,changed,question); });
    refused("BINDING",[&]{ compose(order,files,"Name both markers!"); });
    refused("TEMPLATE",[&]{ compose(manifest(files,"A1 2"),files,"A1 2"); });
    refused("TEMPLATE",[&]{ compose(manifest(files,"<|endoftext|>"),files,"<|endoftext|>"); });

    const auto formatted = "<|im_start|>system\n" + stage.system +
        "<|im_end|>\n<|im_start|>user\n" + stage.text + "<|im_end|>\n<|im_start|>assistant\n";
    checkTemplate(stage,formatted);
    auto bad = formatted;
    bad.erase(bad.find("a\r\nb")+1,1);
    refused("TEMPLATE",[&]{ checkTemplate(stage,bad); });
    refused("TEMPLATE",[&]{ checkTemplate(stage,formatted+stage.text); });
    refused("TEMPLATE",[&]{ checkTemplate(stage,"history"+formatted); });

    // Inject only test counters, with no invocation of the real model here.
    U ticket{};
    ticket[0] = 9;
    const D model = hash("fixture-model");
    const Proof p{ticket,model,stageDigest(stage),500,500,64,0,stage.coverage};
    verifyProof(stage,p,ticket,model,580,64,false);
    refused("BUDGET",[&]{ verifyProof(stage,p,ticket,model,579,64,false); });
    refused("BUDGET",[&]{ verifyProof(stage,p,ticket,model,580,63,false); });
    refused("EVALUATION",[&]{ verifyProof(stage,p,ticket,model,580,64,true); });
    auto partial = p;
    --partial.evaluatedTokens;
    refused("EVALUATION",[&]{ verifyProof(stage,partial,ticket,model,580,64,false); });
    partial.formattedTokens = partial.evaluatedTokens = 0;
    refused("EVALUATION",[&]{ verifyProof(stage,partial,ticket,model,580,64,false); });
    partial=p;
    partial.effectiveOutput=0;
    refused("BUDGET",[&]{ verifyProof(stage,partial,ticket,model,580,64,false); });
    partial=p;
    partial.coverageMapDigest[0]^=1;
    refused("BINDING",[&]{ verifyProof(stage,partial,ticket,model,580,64,false); });
    partial=p;
    partial.stageDigest[0]^=1;
    refused("BINDING",[&]{ verifyProof(stage,partial,ticket,model,580,64,false); });
    refused("BINDING",[&]{ verifyProof(stage,p,ticket,hash("other"),580,64,false); });
    ++ticket[0];
    refused("BINDING",[&]{ verifyProof(stage,p,ticket,model,580,64,false); });
}
} // namespace

int main() {
    try {
        boundary();
        modelInput();
        std::cout << "AP1 T07 PASS stage sizes 4095/4096, 4097 refused, "
                     "literal template, independent range map and injected proof checks\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "T07 failure " << error.what() << '\n';
        return 1;
    }
}
