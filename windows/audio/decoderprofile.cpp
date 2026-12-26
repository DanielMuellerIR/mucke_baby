#include "decoderprofile.h"

namespace Mucke::MediaPrivate {

DecoderProfile verifiedWindowsTimeshiftProfile(QString codec, int decodedSampleRate, const char *) {
    // Bis zur vollständigen PCM-Abnahme eines konkreten Windows-Pakets
    // bleiben alle Windows-Profile live. Eine VLC-Versionsnummer genügt nicht.
    return {codec.toLower(), decodedSampleRate, 0, false};
}

}
