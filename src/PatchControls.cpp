#include "PatchControls.h"
#include "PatchControlBuild.h"
#include <juce_cryptography/juce_cryptography.h>
#include <iomanip>
#include <locale>
#include <sstream>
namespace qnd {
void finalizeControlProfile(PatchControlProfile& profile,const std::string& id) {
    profile.patchId=id;
    profile.adapterFingerprint=patchControlBuildFingerprint;
    std::ostringstream data;
    data.imbue(std::locale::classic());data<<std::setprecision(17)<<id<<'\n'<<patchControlBuildFingerprint<<'\n';
    for(const auto& source:profile.sourceFingerprints)data<<source<<'\n';
    for(size_t i=0;i<profile.controls.size();++i) {
        auto& c=profile.controls[i];
        if(c.enabled() && (c.targets.empty()||c.mappingEvidence.empty()||c.behaviourEvidence.empty())) {
            c.availability=ControlAvailability::notVerified;c.reason="Incomplete control evidence";
        }
        data<<i<<' '<<int(c.availability)<<' '<<c.canonical<<' '<<c.minimum<<' '<<c.maximum<<' '<<c.original<<'\n'
            <<c.mappingEvidence<<'\n'<<c.behaviourEvidence<<'\n'<<c.editRestriction<<'\n';
        for(const auto& t:c.targets) {
            data<<t.partial<<' '<<t.keyLow<<' '<<t.keyHigh<<' '<<t.velocityLow<<' '<<t.velocityHigh<<' '<<t.origin<<' '<<t.units<<'\n';
            for(double v:t.originalValues)data<<v<<' ';data<<'\n';
        }
    }
    const auto payload=data.str();profile.recipeFingerprint=juce::SHA256(payload.data(),payload.size()).toHexString().toStdString();
}
}
