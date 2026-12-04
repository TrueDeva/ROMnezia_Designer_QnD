#include "PatchBrowserModel.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdint>
#include <set>
#include <sstream>
#include <unordered_map>
#include <utility>

namespace qnd {
namespace {
struct BrowserAliasRecord {
    const char* id;
    std::uint16_t canonical;
    std::uint32_t trimBits;
    unsigned char rule;
};
#include "PatchBrowserAliases.inc"

struct BankLabel {
    std::string_view key, display;
};

constexpr std::array<BankLabel,7> orderedBanks {{
    {"SC55", "55 Series"},
    {"SCVA", "Studio Bank"},
    {"GM98", "General MIDI"},
    {"VSC32", "Virtual Bank"},
    {"SC88", "88 Series"},
    {"MT-32", "LA Tones"},
    {"MU-10 Experimental", "Experimental Oboe"},
}};

// These are exact catalog titles. The original spelling remains searchable
// and stays in the catalog for exact playback and Research.
constexpr std::pair<std::string_view,std::string_view> publicTitles[] {
    {"606 Dist.Tom", "Distorted Analog Tom"},
    {"606 Tom", "Compact Analog Tom"},
    {"808 Claves", "Analog Claves"},
    {"808 Conga", "Analog Conga"},
    {"808 Cowbell", "Analog Cowbell"},
    {"808 Crash", "Analog Crash"},
    {"808 Hi Hat C", "Closed Analog Hi-Hat"},
    {"808 Hi Hat O", "Open Analog Hi-Hat"},
    {"808 Kick", "Deep Analog Kick"},
    {"808 Maracas", "Analog Maracas"},
    {"808 Rimshot", "Analog Rimshot"},
    {"808 Snare", "Classic Analog Snare"},
    {"808 Tom", "Deep Analog Tom"},
    {"909 HandClap", "Punch Machine Clap"},
    {"909 SD", "Punch Machine Snare"},
    {"909 Tom", "Punch Machine Tom"},
    {"CM-64/32L", "LA Rhythm Kit"},
    {"CR-78", "Vintage Rhythm Kit"},
    {"D-50 Fat Saw", "Fat Digital Saw"},
    {"D-50 Organ", "Digital Organ"},
    {"D-50 Retour", "Digital Retour"},
    {"D-50 Saw", "Digital Saw"},
    {"EG+Rhodes 1", "Guitar + Tine EP 1"},
    {"EG+Rhodes 2", "Guitar + Tine EP 2"},
    {"Hard Rhodes", "Hard Tine EP"},
    {"JP 5th Saw", "Fifth Saw"},
    {"JP Bell", "Poly Synth Bell"},
    {"JP DoubleSaw", "Double Saw"},
    {"JP Saw Str.", "Saw Strings"},
    {"JP Soft Pad", "Soft Poly Pad"},
    {"JP Strings", "Poly Synth Strings"},
    {"JP SuperSaw", "Stacked Saw"},
    {"JP-4 Bass", "Four-Voice Bass"},
    {"JP-8 Bass", "Eight-Voice Bass"},
    {"JP-8 Square", "Eight-Voice Square"},
    {"JP8 BsLead 1", "Poly Bass Lead 1"},
    {"JP8 BsLead 2", "Poly Bass Lead 2"},
    {"JP8 Clav. 1", "Poly Clav 1"},
    {"JP8 Clav. 2", "Poly Clav 2"},
    {"JP8 PulseLd1", "Poly Pulse Lead 1"},
    {"JP8 PulseLd2", "Poly Pulse Lead 2"},
    {"JP8 PulseLd3", "Poly Pulse Lead 3"},
    {"JP8 Sqr Pad", "Poly Square Pad"},
    {"JP8000 5thFB", "Fifth Feedback"},
    {"JP8000 Clav.", "Stacked Synth Clav"},
    {"JP8000 Saw", "Bright Stacked Saw"},
    {"JP8000 TWM", "Shaped Synth Wave"},
    {"JP8000DistLd", "Distorted Synth Lead"},
    {"JP8000Fd Osc", "Feedback Oscillator"},
    {"JP8000SawBrs", "Stacked Saw Brass"},
    {"JUNO Bell", "Analog Poly Bell"},
    {"JUNO Brass", "Analog Poly Brass"},
    {"JUNO Organ", "Analog Poly Organ"},
    {"JUNO Rave", "Analog Rave"},
    {"JUNO Strings", "Analog Poly Strings"},
    {"JUNO Sub Osc", "Analog Sub Osc"},
    {"JUNOFullStr.", "Full Analog Strings"},
    {"JX8P Vox", "Analog Poly Vox"},
    {"Kicked TB303", "Kicked Acid Bass"},
    {"LA Brass Ld", "Digital Brass Lead"},
    {"LA Saw", "Layered Digital Saw"},
    {"MellowRhodes", "Mellow Tine EP"},
    {"Nylon+Rhodes", "Nylon + Tine EP"},
    {"OB Strings", "Wide Analog Strings"},
    {"OB2 Saw", "Wide Analog Saw"},
    {"P5 Bass", "Five-Voice Bass"},
    {"P5 Brass", "Five-Voice Brass"},
    {"P5 Saw Lead", "Five-Voice Saw Lead"},
    {"P5 Square", "Five-Voice Square"},
    {"P5 Sync Lead", "Five-Voice Sync Lead"},
    {"SH-101 Saw", "Mono Analog Saw"},
    {"SH-5 Brass", "Mono Analog Brass"},
    {"SH-5 Bs.Lead", "Mono Bass Lead"},
    {"SH101 Base 1", "Mono Bass 1"},
    {"SH101 Bass 1", "Mono Analog Bass 1"},
    {"SH101 Bass 2", "Mono Analog Bass 2"},
    {"SH101 Bass 3", "Mono Analog Bass 3"},
    {"Shmoog", "Vintage Mono Lead"},
    {"SilentRhodes", "Soft Tine EP"},
    {"TB303 Bass", "Classic Acid Bass"},
    {"TB303 Bass 2", "Acid Bass 2"},
    {"TB303 DistBs", "Distorted Acid Bass"},
    {"TB303 Saw Bs", "Acid Saw Bass"},
    {"TB303 Sqr Bs", "Acid Square Bass"},
    {"TR-606", "Compact Drum Machine"},
    {"TR-707", "Digital Drum Machine"},
    {"TR-808", "Classic Drum Machine"},
    {"TR-808/909", "Hybrid Drum Machine"},
    {"TR-909", "Punch Drum Machine"},
};

std::string bank(const Patch& p) {
    if(p.id.starts_with("roland.sc55."))return "SC55";
    if(p.id.starts_with("roland.scva."))return "SCVA";
    if(p.id.starts_with("microsoft.gm98."))return "GM98";
    if(p.id.starts_with("roland.vsc32."))return "VSC32";
    if(p.id.starts_with("roland.sc88."))return "SC88";
    if(p.id.starts_with("roland.mt32."))return "MT-32";
    if(p.id.starts_with("yamaha.mu10.experimental."))return "MU-10 Experimental";
    return p.source.empty() ? "Other" : p.source;
}

std::string_view publicBankName(std::string_view key) {
    for(const auto& entry:orderedBanks)
        if(entry.key==key)return entry.display;
    return key;
}

std::string_view internalBankKey(std::string_view label) {
    for(const auto& entry:orderedBanks)
        if(entry.display==label)return entry.key;
    return label;
}

std::string_view publicMapName(const Patch& p, std::string_view bankLabel) {
    if(p.id.starts_with("roland.vsc32.")) {
        if(p.id.find(".sc88pro.")!=std::string::npos)return "Extended";
        if(p.id.find(".sc88.")!=std::string::npos)return "88 Series";
        if(p.id.find(".sc55.")!=std::string::npos)return "55 Series";
    }
    if(p.id.starts_with("roland.scva.sc8820-map.") || p.id.starts_with("roland.scva.sc8820."))return "Extended";
    if(p.id.starts_with("roland.scva.sc88pro-map.") || p.id.starts_with("roland.scva.sc88pro."))return "Expanded";
    if(p.id.starts_with("roland.scva.sc88-map.") || p.id.starts_with("roland.scva.sc88."))return "88 Series";
    if(p.id.starts_with("roland.scva.sc55-map.") || p.id.starts_with("roland.scva.sc55."))return "55 Series";
    return bankLabel;
}

std::string lower(std::string_view s) {
    std::string value(s);
    std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return char(std::tolower(c));});
    return value;
}
bool containsWords(const std::string& text,const std::vector<std::string>& words) {
    return std::all_of(words.begin(),words.end(),[&](const auto& word){return text.find(word)!=std::string::npos;});
}
int bankRank(std::string_view name) {
    const auto found=std::find_if(orderedBanks.begin(),orderedBanks.end(),
        [name](const auto& entry){return entry.key==name;});
    return int(found-orderedBanks.begin());
}
int mapRank(const Patch& p) {
    if(p.id.starts_with("roland.scva."))return p.id.find(".sc8820-map.")!=std::string::npos?0:1;
    if(p.id.starts_with("roland.vsc32."))return p.id.find(".sc88pro.")!=std::string::npos?0:p.id.find(".sc88.")!=std::string::npos?1:2;
    return 0;
}
const char* ruleName(unsigned char rule) noexcept {
    switch(rule) {
        case 1:return "VSC normalized definition + matching QnD trim/control policy";
        case 2:return "SCVA exact reference + matching QnD trim/control policy";
        case 3:return "Drum kit excluded from melodic identity audit";
        case 4:return "Unclassified compatibility address retained unchanged";
        default:return "Other engine identity retained unchanged";
    }
}
}

std::string patchDisplayName(const Patch& patch) {
    for(const auto& [original, label]:publicTitles)
        if(original==patch.name)return std::string(label);
    return patch.name;
}

std::string patchBankDisplayName(const Patch& patch) {
    const auto key=bank(patch);
    return std::string(publicBankName(key));
}

std::string patchBankDetailDisplayName(const Patch& patch) {
    if(patch.id.starts_with("yamaha.mu10.experimental.") && patch.bankLabel=="XG")
        return "Capital tones";
    return patch.bankLabel;
}

PatchBrowserModel::PatchBrowserModel(const std::vector<Patch>& patches)
    : patches_(patches),canonical_(patches.size()),aliases_(patches.size()),
      banks_(patches.size()),search_(patches.size()),rules_(patches.size()) {
    std::unordered_map<std::string_view,int> exact;
    for(int i=0;i<int(patches_.size());++i)exact.emplace(patches_[std::size_t(i)].id,i);
    std::unordered_map<std::string_view,const BrowserAliasRecord*> evidence;
    for(const auto& record:browserAliasRecords)evidence.emplace(record.id,&record);
    for(int i=0;i<int(patches_.size());++i) {
        const auto& p=patches_[std::size_t(i)];canonical_[std::size_t(i)]=i;
        banks_[std::size_t(i)]=bank(p);
        rules_[std::size_t(i)]=p.object==PatchObject::drumKit ? 3 :
            (banks_[std::size_t(i)]=="VSC32" || banks_[std::size_t(i)]=="SCVA") ? 4 : 0;
        const auto match=evidence.find(p.id);
        if(match!=evidence.end()) {
            const auto& r=*match->second;rules_[std::size_t(i)]=r.rule;
            const auto& target=browserAliasRecords[r.canonical];
            const auto found=exact.find(target.id);
            // A new/mutated catalog or changed trim cannot silently inherit a
            // stale presentation group. Source-policy drift is also a gate in
            // Prepare-PatchBrowserAliases.py --check using current profiles.
            if((r.rule==1 || r.rule==2) && found!=exact.end() && p.object==PatchObject::melodic &&
               patches_[std::size_t(found->second)].object==PatchObject::melodic &&
               bank(patches_[std::size_t(found->second)])==banks_[std::size_t(i)] &&
               std::bit_cast<std::uint32_t>(p.trimDb)==r.trimBits &&
               std::bit_cast<std::uint32_t>(patches_[std::size_t(found->second)].trimDb)==target.trimBits)
                canonical_[std::size_t(i)]=found->second;
            else if(r.rule==1 || r.rule==2)rules_[std::size_t(i)]=4;
        }
        const auto publicBank=publicBankName(banks_[std::size_t(i)]);
        search_[std::size_t(i)]=lower(p.id+" "+p.name+" "+p.source+" "+p.category+" "+p.bankLabel+" "+patchObjectLabel(p.object)+" "+banks_[std::size_t(i)]+
            " "+patchDisplayName(p)+" "+std::string(publicBank)+" "+std::string(publicMapName(p,publicBank))+" "+patchBankDetailDisplayName(p)+
            " bank "+std::to_string(p.bankMsb)+" msb "+std::to_string(p.bankMsb)+
            " map "+std::to_string(p.bankLsb)+" program "+std::to_string(p.program+1)+" wire "+std::to_string(p.program));
    }
    for(int i=0;i<int(patches_.size());++i)aliases_[std::size_t(canonical_[std::size_t(i)])].push_back(i);
}

bool PatchBrowserModel::valid(int i) const noexcept {return i>=0 && std::size_t(i)<patches_.size();}
int PatchBrowserModel::canonicalIndexForExact(int i) const noexcept {return valid(i)?canonical_[std::size_t(i)]:-1;}
std::string PatchBrowserModel::bankForExact(int i) const {return valid(i)?banks_[std::size_t(i)]:std::string{};}
std::string PatchBrowserModel::bankDisplayNameForExact(int i) const {
    return valid(i)?std::string(publicBankName(banks_[std::size_t(i)])):std::string{};
}
const std::vector<int>& PatchBrowserModel::aliasesForExact(int i) const noexcept {
    static const std::vector<int> empty;
    return valid(i)?aliases_[std::size_t(canonical_[std::size_t(i)])]:empty;
}
std::size_t PatchBrowserModel::aliasCountForExact(int i) const noexcept {return aliasesForExact(i).size();}
const char* PatchBrowserModel::groupingRuleForExact(int i) const noexcept {return valid(i)?ruleName(rules_[std::size_t(i)]):"Unknown address";}

std::vector<std::string> PatchBrowserModel::bankNames() const {
    std::set<std::string> present(banks_.begin(),banks_.end());std::vector<std::string> result;
    for(const auto& entry:orderedBanks)
        if(present.erase(std::string(entry.key)))result.emplace_back(entry.display);
    result.insert(result.end(),present.begin(),present.end());return result;
}
std::vector<std::string> PatchBrowserModel::familyNames(std::string_view selectedBank) const {
    selectedBank=internalBankKey(selectedBank);
    std::set<std::string> values;
    for(std::size_t i=0;i<patches_.size();++i)if(selectedBank.empty()||banks_[i]==selectedBank)values.insert(patches_[i].category);
    return {values.begin(),values.end()};
}
std::vector<int> PatchBrowserModel::visiblePatchIndices(std::string_view selectedBank,std::string_view family,
                                                       std::string_view query,bool allAddresses) const {
    selectedBank=internalBankKey(selectedBank);
    std::vector<std::string> words;std::istringstream stream(lower(query));std::string word;
    while(stream>>word)words.push_back(std::move(word));
    std::vector<int> result;
    const auto matches=[&](int index){const auto i=std::size_t(index);return
        (selectedBank.empty()||banks_[i]==selectedBank)&&(family.empty()||patches_[i].category==family)&&containsWords(search_[i],words);};
    for(int i=0;i<int(patches_.size());++i) {
        if(allAddresses) {if(matches(i))result.push_back(i);}
        else if(canonical_[std::size_t(i)]==i &&
                std::any_of(aliases_[std::size_t(i)].begin(),aliases_[std::size_t(i)].end(),matches))result.push_back(i);
    }
    std::stable_sort(result.begin(),result.end(),[&](int a,int b){
        const auto ar=bankRank(banks_[std::size_t(a)]),br=bankRank(banks_[std::size_t(b)]);
        if(ar!=br)return ar<br;
        if(ar==int(orderedBanks.size()) && banks_[std::size_t(a)]!=banks_[std::size_t(b)])return banks_[std::size_t(a)]<banks_[std::size_t(b)];
        const auto am=mapRank(patches_[std::size_t(a)]),bm=mapRank(patches_[std::size_t(b)]);
        if(am!=bm)return am<bm;
        return a<b;
    });
    return result;
}

std::string PatchBrowserModel::displayName(int index,bool allAddresses) const {
    if(!valid(index))return {};
    const auto& p=patches_[std::size_t(index)];auto label=patchDisplayName(p);
    if(!allAddresses && p.object==PatchObject::melodic &&
       ((banks_[std::size_t(index)]=="SCVA"&&p.id.find(".sc8820-map.")==std::string::npos) ||
        (banks_[std::size_t(index)]=="VSC32"&&p.id.find(".sc88pro.")==std::string::npos))) {
        label+=" · ";
        label+=publicMapName(p,publicBankName(banks_[std::size_t(index)]));
    }
    return label;
}
std::string PatchBrowserModel::provenance(int index,bool allAddresses) const {
    if(!valid(index))return {};
    const auto& p=patches_[std::size_t(index)];
    const auto bankLabel=publicBankName(banks_[std::size_t(index)]);
    const auto mapLabel=publicMapName(p,bankLabel);
    std::string value(bankLabel);
    if(mapLabel!=bankLabel) {
        value+=" / ";
        value+=mapLabel;
    }
    if(allAddresses)value+=" / MSB "+std::to_string(p.bankMsb)+" / PC "+std::to_string(p.program+1);
    else {value+=" / "+patchBankDetailDisplayName(p);const auto count=aliasCountForExact(index);if(count>1)value+=" / "+std::to_string(count)+" addresses";}
    return value;
}
std::string PatchBrowserModel::tooltip(int index,bool allAddresses,int selectedExact) const {
    if(!valid(index))return {};
    const auto& p=patches_[std::size_t(index)];
    const auto describe=[&](int i){const auto&p=patches_[std::size_t(i)];return p.name+" / "+p.source+" / "+p.category+" / "+p.bankLabel+
        "\n"+p.id+" (MSB "+std::to_string(p.bankMsb)+", map "+std::to_string(p.bankLsb)+", PC "+std::to_string(p.program+1)+", wire "+std::to_string(p.program)+")";};
    std::string result=describe(index);
    if(!allAddresses && valid(selectedExact) && selectedExact!=index && canonicalIndexForExact(selectedExact)==index)
        result="Selected layer retains its exact compatibility address:\n"+describe(selectedExact)+"\n\nBrowser sound entry:\n"+result;
    result+="\n";result+=groupingRuleForExact(index);
    if(p.id.starts_with("roland.sc88.sc88-map.")) {
        result+="\nSC-88 alpha provenance: prepared model roland.canvas.sc88-scva-reference; native control map v1.01 + reconstructed Wave v1.00; QnD's four-tap sampler applies the SCCore 1.1.6 software-reference 128x4 coefficient table; equivalence to SCCore's interpolation algorithm is unverified. Pitch uses the QnD Q14/GS equations from archived ADEL source; the zone pitch-ratio candidate and tone pitch-curve selector are preserved but not applied; native reader, field units and tuning law are unverified. For absent variation tones, QnD source falls back to the same program in Bank 0; native missing-tone semantics are unverified. QnD prepares DPCM/loop data from the reconstructed Wave bytes; native firmware DPCM/loop reader semantics are unverified. Native SC-88 interpolation law and hardware/audio parity are unverified.";
    }
    if(!allAddresses && aliasCountForExact(index)>1) {
        result+="\nCompatibility addresses:";std::size_t shown=0;
        for(const auto alias:aliasesForExact(index)) {if(shown++==8)break;const auto&p=patches_[std::size_t(alias)];result+="\n"+p.name+" / "+p.id;}
        if(aliasCountForExact(index)>8)result+="\n+ "+std::to_string(aliasCountForExact(index)-8)+" more; use All compatibility addresses.";
        result+="\nGrouping is presentation only; saved engine, trim and control identities remain exact.";
    }
    return result;
}
} // namespace qnd
