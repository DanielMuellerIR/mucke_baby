#pragma once

#include "../../linux/src/media/timeshift.h"

namespace Mucke::MediaPrivate {

// Das Windows-Paket braucht eigene Messwerte für jede Kombination aus
// Decoder, Codec und Abtastrate. Die Linux-Freigaben gelten hier nicht.
DecoderProfile verifiedWindowsTimeshiftProfile(QString codec, int decodedSampleRate, const char *vlcVersion);

}
