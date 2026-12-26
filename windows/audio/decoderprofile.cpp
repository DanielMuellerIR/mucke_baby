#include "decoderprofile.h"

namespace Mucke::MediaPrivate {

DecoderProfile verifiedWindowsTimeshiftProfile(QString codec, int decodedSampleRate, const char *vlcVersion) {
    DecoderProfile profile{codec.toLower(), decodedSampleRate, 0, false};
#if defined(MUCKE_WINDOWS_PCM_PROOF_BUILD) && MUCKE_WINDOWS_PCM_PROOF_BUILD
    // Nur im separaten Decoder-Prüfbuild Kandidaten mit dem echten Puffer
    // testen. Das Prüfsystem vergleicht jeden PCM-Wert vor der Freigabe.
    const bool mp3 = profile.codec == QStringLiteral("mp3");
    const bool aac = profile.codec == QStringLiteral("aac");
    const int rate = decodedSampleRate;
    const bool standardRate = rate == 48000 || rate == 44100 || rate == 32000;
    const bool lowerMp3Rate = mp3 && (rate == 24000 || rate == 22050 || rate == 16000);
    if ((mp3 || aac) && (standardRate || lowerMp3Rate) && QByteArray(vlcVersion).startsWith("3.")) {
        // Bei 32/16 kHz blieb mit einem Frame ein vollständiger MP3-Frame
        // zu viel im Windows-PCM. Zwei Frames sind der neue Prüfkandidat.
        profile.clockCorrectionFrames = mp3 ? 2 : (rate == 32000 ? 1 : 0);
        profile.verified = true;
    }
#else
    Q_UNUSED(vlcVersion);
    // Die ausgelieferte App spielt bis zur PCM-Abnahme live. Eine
    // Versionsnummer belegt keinen konkreten geprüften Windows-Decoder.
#endif
    return profile;
}

}
