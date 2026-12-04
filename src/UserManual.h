#pragma once

#if QND_HAS_USER_MANUAL
#include <QndManualData.h>
#include <juce_cryptography/juce_cryptography.h>

namespace qnd {
inline juce::File cacheUserManual()
{
    const auto* bytes = QndManualData::qndusermanual_pdf;
    const auto size = size_t(QndManualData::qndusermanual_pdfSize);
    const auto content = juce::SHA256(bytes, size);
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("ROMnezia QnD").getChildFile(content.toHexString());
    const auto pdf = folder.getChildFile("ROMnezia Designer QnD - User Manual.pdf");
    if (pdf.existsAsFile() && juce::SHA256(pdf) == content)
        return pdf;
    if (folder.createDirectory().failed() || !pdf.replaceWithData(bytes, size))
        return {};
    return pdf;
}
}
#endif
