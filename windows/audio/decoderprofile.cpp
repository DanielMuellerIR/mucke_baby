#include "decoderprofile.h"

namespace Mucke::MediaPrivate {

DecoderProfile verifiedWindowsTimeshiftProfile(QString codec, int decodedSampleRate, const char *vlcVersion) {
    DecoderProfile profile{codec.toLower(), decodedSampleRate, 0, false};
#if defined(MUCKE_WINDOWS_PCM_PROOF_BUILD) || defined(MUCKE_TESTED_LIBVLC)
    // CMake prüft beide Bibliotheken und alle Plugins. Die separate
    // Prüf-EXE darf auch mit einem neuen Kandidaten Messdaten liefern.
    const bool mp3 = profile.codec == QStringLiteral("mp3");
    const bool aac = profile.codec == QStringLiteral("aac");
    const int rate = decodedSampleRate;
    const bool standardRate = rate == 48000 || rate == 44100 || rate == 32000;
    const bool lowerMp3Rate = mp3 && (rate == 24000 || rate == 22050 || rate == 16000);
    if ((mp3 || aac) && (standardRate || lowerMp3Rate) && QByteArray(vlcVersion) == "3.0.24 Vetinari") {
        // Bei 32/16 kHz blieb mit einem Frame ein vollständiger MP3-Frame
        // zu viel im Windows-PCM. Mit zwei Frames stimmen alle sechs Raten.
        profile.clockCorrectionFrames = mp3 ? 2 : (rate == 32000 ? 1 : 0);
        profile.verified = true;
    }
#else
    Q_UNUSED(vlcVersion);
    // Ein abweichendes Paket spielt ausschließlich live.
#endif
    return profile;
}

}
