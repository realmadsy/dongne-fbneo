// WASAPI (Windows Audio Session API) audio output module for FBNeo
// - dink 2026
#include "burner.h"
#include "aud_dsp.h"

#include <mmdeviceapi.h>
#include <audioclient.h>

#ifdef _MSC_VER
#pragma comment(lib, "ole32")
#endif

// These flags are missing from some older SDK / MinGW headers
#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM		0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY	0x08000000
#endif
#ifndef AUDCLNT_E_DEVICE_INVALIDATED
#define AUDCLNT_E_DEVICE_INVALIDATED			((HRESULT)0x88890004L)
#endif
#ifndef AUDCLNT_E_RESOURCES_INVALIDATED
#define AUDCLNT_E_RESOURCES_INVALIDATED			((HRESULT)0x88890026L)
#endif
#ifndef WAVE_FORMAT_IEEE_FLOAT
#define WAVE_FORMAT_IEEE_FLOAT					0x0003
#endif
#ifndef WAVE_FORMAT_EXTENSIBLE
#define WAVE_FORMAT_EXTENSIBLE					0xFFFE
#endif

// GUIDs are defined locally so we don't depend on __uuidof() or the uuid/ksuser libs
static const GUID FBN_CLSID_MMDeviceEnumerator	= { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const GUID FBN_IID_IMMDeviceEnumerator	= { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const GUID FBN_IID_IAudioClient			= { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const GUID FBN_IID_IAudioRenderClient	= { 0xf294acfc, 0x3146, 0x4483, { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 } };
static const GUID FBN_SUBTYPE_PCM				= { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID FBN_SUBTYPE_IEEE_FLOAT		= { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
// PKEY_Device_FriendlyName
static const PROPERTYKEY FBN_PKEY_Device_FriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

#define WASAPI_PLUGIN		2							// our index in nAudSampleRate[] / nAudDSPModule[]
#define REFTIMES_PER_SEC	10000000

static IMMDeviceEnumerator* pEnumerator = NULL;
static IMMDevice* pDevice = NULL;
static IAudioClient* pAudioClient = NULL;
static IAudioRenderClient* pRenderClient = NULL;
static HANDLE hWasapiEvent = NULL;

int (*WasapiGetNextSound)(int);						// Callback used to request more sound
static int WasapiSetVolume(); // forward

static int nWasapiFps = 0;							// Application fps * 100
static float fWasapiVol = 1.0f;						// Software volume (allows > 100%)

static UINT32 nBufferFrames = 0;					// Size of the WASAPI buffer (frames)
static UINT32 nTargetFrames = 0;					// How full we keep the buffer (frames) = latency

static bool bStreamStarted = false;
static bool bEventDriven = false;					// false: fall back to polling
static bool bBlanked = false;						// AudBlankSound() was called during SoundCheck

// Output format actually used by the stream
enum { FMT_S16 = 0, FMT_S24, FMT_S32, FMT_F32 };
static int nOutFormat = FMT_S16;
static int nOutChannels = 2;
static int nOutBlockAlign = 4;
static bool bAutoConvert = false;

static TCHAR szDeviceName[128] = _T("");

// Device-lost handling
static bool bDeviceLost = false;
static DWORD nLastReopenTry = 0;
static DWORD nLostLastFrame = 0;

static int WasapiGetNextSoundFiller(int)
{
	if (nAudNextSound == NULL) {
		return 1;
	}
	AudWriteSilence();

	return 0;
}

static int WasapiSetCallback(int (*pCallback)(int))
{
	if (pCallback == NULL) {
		WasapiGetNextSound = WasapiGetNextSoundFiller;
	} else {
		WasapiGetNextSound = pCallback;
	}

	return 0;
}

// Sample conversion: 16-bit stereo -> device format, with software volume

static inline INT32 WasapiClip16(INT32 s)
{
	if (s > 32767) return 32767;
	if (s < -32768) return -32768;
	return s;
}

static void WasapiConvert(BYTE* pDst, const INT16* pSrc, UINT32 nFrames)
{
	const bool bFullVol = (fWasapiVol == 1.0f);
	const INT32 nVol = (INT32)(fWasapiVol * 65536.0f);	// 16.16 fixed point

	for (UINT32 i = 0; i < nFrames; i++) {
		INT32 l = pSrc[i * 2 + 0];
		INT32 r = pSrc[i * 2 + 1];

		if (!bFullVol) {
			l = WasapiClip16((INT32)(((INT64)l * nVol) >> 16));
			r = WasapiClip16((INT32)(((INT64)r * nVol) >> 16));
		}

		switch (nOutFormat) {
			case FMT_S16: {
				INT16* d = (INT16*)pDst;
				d[0] = (INT16)l;
				d[1] = (INT16)r;
				for (int c = 2; c < nOutChannels; c++) d[c] = 0;
				break;
			}
			case FMT_S24: {
				BYTE* d = pDst;
				INT32 v[2] = { l << 8, r << 8 };
				for (int c = 0; c < 2; c++) {
					d[c * 3 + 0] = (BYTE)(v[c] & 0xff);
					d[c * 3 + 1] = (BYTE)((v[c] >> 8) & 0xff);
					d[c * 3 + 2] = (BYTE)((v[c] >> 16) & 0xff);
				}
				memset(d + 6, 0, (nOutChannels - 2) * 3);
				break;
			}
			case FMT_S32: {
				INT32* d = (INT32*)pDst;
				d[0] = l << 16;
				d[1] = r << 16;
				for (int c = 2; c < nOutChannels; c++) d[c] = 0;
				break;
			}
			case FMT_F32: {
				float* d = (float*)pDst;
				d[0] = (float)l * (1.0f / 32768.0f);
				d[1] = (float)r * (1.0f / 32768.0f);
				for (int c = 2; c < nOutChannels; c++) d[c] = 0.0f;
				break;
			}
		}

		pDst += nOutBlockAlign;
	}
}

// Device / stream setup

static void WasapiReleaseStream()
{
	if (pAudioClient && bStreamStarted) {
		pAudioClient->Stop();
	}
	bStreamStarted = false;

	RELEASE(pRenderClient);
	RELEASE(pAudioClient);
	RELEASE(pDevice);
	RELEASE(pEnumerator);
}

static void WasapiGetDeviceName()
{
	szDeviceName[0] = 0;

	IPropertyStore* pProps = NULL;
	if (pDevice && SUCCEEDED(pDevice->OpenPropertyStore(STGM_READ, &pProps))) {
		PROPVARIANT varName;
		PropVariantInit(&varName);
		if (SUCCEEDED(pProps->GetValue(FBN_PKEY_Device_FriendlyName, &varName)) && varName.vt == VT_LPWSTR && varName.pwszVal) {
#if defined (_UNICODE)
			wcsncpy(szDeviceName, varName.pwszVal, 127);
#else
			WideCharToMultiByte(CP_ACP, 0, varName.pwszVal, -1, szDeviceName, 128, NULL, NULL);
#endif
			szDeviceName[127] = 0;
		}
		PropVariantClear(&varName);
		pProps->Release();
	}
}

// Work out how to feed a given (mix) format; returns 0 if we can handle it
static int WasapiParseFormat(const WAVEFORMATEX* pwfx)
{
	if (pwfx->nChannels < 2) {
		return 1;
	}

	bool bFloat = false;
	bool bPCM = false;

	if (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
		bFloat = true;
	} else if (pwfx->wFormatTag == WAVE_FORMAT_PCM) {
		bPCM = true;
	} else if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
		const WAVEFORMATEXTENSIBLE* pwfxe = (const WAVEFORMATEXTENSIBLE*)pwfx;
		if (IsEqualGUID(pwfxe->SubFormat, FBN_SUBTYPE_IEEE_FLOAT)) bFloat = true;
		if (IsEqualGUID(pwfxe->SubFormat, FBN_SUBTYPE_PCM))        bPCM = true;
	}

	if (bFloat && pwfx->wBitsPerSample == 32) {
		nOutFormat = FMT_F32;
	} else if (bPCM && pwfx->wBitsPerSample == 16) {
		nOutFormat = FMT_S16;
	} else if (bPCM && pwfx->wBitsPerSample == 24) {
		nOutFormat = FMT_S24;
	} else if (bPCM && pwfx->wBitsPerSample == 32) {
		nOutFormat = FMT_S32;
	} else {
		return 1;
	}

	nOutChannels = pwfx->nChannels;
	nOutBlockAlign = pwfx->nBlockAlign;

	return 0;
}

// Activate a fresh IAudioClient on pDevice and initialise it. A client can only be
// Initialize()d once, so every attempt gets its own instance.
static HRESULT WasapiTryInit(const WAVEFORMATEX* pwfx, DWORD nFlags, REFERENCE_TIME hnsBuffer)
{
	RELEASE(pAudioClient);

	HRESULT hr = pDevice->Activate(FBN_IID_IAudioClient, CLSCTX_ALL, NULL, (void**)&pAudioClient);
	if (FAILED(hr)) {
		return hr;
	}

	hr = pAudioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, nFlags, hnsBuffer, 0, pwfx, NULL);
	if (FAILED(hr)) {
		RELEASE(pAudioClient);
	}

	return hr;
}

static int WasapiOpenStream()
{
	HRESULT hr;

	if (FAILED(hr = CoCreateInstance(FBN_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, FBN_IID_IMMDeviceEnumerator, (void**)&pEnumerator))) {
		return 1;
	}

	if (FAILED(hr = pEnumerator->GetDefaultAudioEndpoint(eRender, eConsole, &pDevice))) {
		WasapiReleaseStream();
		return 1;
	}

	WasapiGetDeviceName();

	// The buffer we ask for holds nAudSegCount frames of emulation - same latency as the other plugins.
	REFERENCE_TIME hnsBuffer = (REFERENCE_TIME)REFTIMES_PER_SEC * nAudSegLen * nAudSegCount / nAudSampleRate[WASAPI_PLUGIN];

	// Our native format: 16-bit stereo PCM at the selected rate
	WAVEFORMATEX wfx;
	memset(&wfx, 0, sizeof(wfx));
	wfx.wFormatTag = WAVE_FORMAT_PCM;
	wfx.nChannels = 2;
	wfx.nSamplesPerSec = nAudSampleRate[WASAPI_PLUGIN];
	wfx.wBitsPerSample = 16;
	wfx.nBlockAlign = 4;
	wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
	wfx.cbSize = 0;

	const DWORD nAutoConv = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

	bEventDriven = true;
	bAutoConvert = true;
	nOutFormat = FMT_S16; nOutChannels = 2; nOutBlockAlign = 4;

	// 1) 16-bit stereo, let Windows resample/convert to the mix format (Win7+)
	hr = WasapiTryInit(&wfx, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | nAutoConv, hnsBuffer);

	// 2) Device mix format, converted by us (only possible if the rate matches)
	if (FAILED(hr)) {
		WAVEFORMATEX* pMix = NULL;
		IAudioClient* pTmp = NULL;

		bAutoConvert = false;

		if (SUCCEEDED(pDevice->Activate(FBN_IID_IAudioClient, CLSCTX_ALL, NULL, (void**)&pTmp))) {
			if (SUCCEEDED(pTmp->GetMixFormat(&pMix)) && pMix) {
				if (pMix->nSamplesPerSec == (DWORD)nAudSampleRate[WASAPI_PLUGIN] && WasapiParseFormat(pMix) == 0) {
					hr = WasapiTryInit(pMix, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hnsBuffer);
					if (FAILED(hr)) {
						bEventDriven = false;
						hr = WasapiTryInit(pMix, 0, hnsBuffer);
					}
				}
				CoTaskMemFree(pMix);
			}
			pTmp->Release();
		}
	}

	// 3) Last resort: auto-convert without event callback (polling)
	if (FAILED(hr)) {
		bEventDriven = false;
		bAutoConvert = true;
		nOutFormat = FMT_S16; nOutChannels = 2; nOutBlockAlign = 4;
		hr = WasapiTryInit(&wfx, nAutoConv, hnsBuffer);
	}

	if (FAILED(hr) || pAudioClient == NULL) {
#ifdef PRINT_DEBUG_INFO
		bprintf(0, _T("*** WASAPI: unable to initialise audio client (0x%08x).\n"), hr);
#endif
		WasapiReleaseStream();
		return 1;
	}

	if (bEventDriven) {
		if (FAILED(pAudioClient->SetEventHandle(hWasapiEvent))) {
			WasapiReleaseStream();
			return 1;
		}
	}

	if (FAILED(pAudioClient->GetBufferSize(&nBufferFrames))) {
		WasapiReleaseStream();
		return 1;
	}

	if (FAILED(pAudioClient->GetService(FBN_IID_IAudioRenderClient, (void**)&pRenderClient))) {
		WasapiReleaseStream();
		return 1;
	}

	// Keep the buffer filled up to nAudSegCount segs (or as much as fits)
	nTargetFrames = nAudSegLen * nAudSegCount;
	if (nTargetFrames > nBufferFrames) {
		nTargetFrames = nBufferFrames;
	}
	if (nTargetFrames < (UINT32)nAudSegLen) {
		// WASAPI gave us a buffer smaller than one frame of sound - can't work with that
		WasapiReleaseStream();
		return 1;
	}

	return 0;
}

// Fill the buffer up to the target with silence
static void WasapiPrefill()
{
	UINT32 nPadding = 0;
	BYTE* pData = NULL;

	if (pAudioClient == NULL || pRenderClient == NULL) {
		return;
	}
	if (FAILED(pAudioClient->GetCurrentPadding(&nPadding))) {
		return;
	}

	// leave room for one seg so the first SoundCheck can run a frame immediately
	INT32 nFill = (INT32)nTargetFrames - (INT32)nAudSegLen - (INT32)nPadding;
	if (nFill > 0 && SUCCEEDED(pRenderClient->GetBuffer(nFill, &pData))) {
		pRenderClient->ReleaseBuffer(nFill, AUDCLNT_BUFFERFLAGS_SILENT);
	}
}

static int WasapiStartStream()
{
	if (pAudioClient == NULL) {
		return 1;
	}

	WasapiPrefill();

	if (FAILED(pAudioClient->Start())) {
		return 1;
	}
	bStreamStarted = true;

	return 0;
}

// Default device changed / unplugged etc. Try to reopen on the (new) default device.
static int WasapiReopen()
{
	WasapiReleaseStream();
	ResetEvent(hWasapiEvent);

	if (WasapiOpenStream()) {
		return 1;
	}

	if (bAudPlaying) {
		if (WasapiStartStream()) {
			WasapiReleaseStream();
			return 1;
		}
	}

	return 0;
}

static void WasapiDeviceLost()
{
#ifdef PRINT_DEBUG_INFO
	bprintf(0, _T("*** WASAPI: audio device lost, will try to reopen.\n"));
#endif
	WasapiReleaseStream();
	bDeviceLost = true;
	nLastReopenTry = timeGetTime();
	nLostLastFrame = nLastReopenTry;
}

// Plugin interface

static int WasapiBlankSound()
{
	if (nAudNextSound) {
		AudWriteSilence();
	}

	// Throw away whatever is queued in the device buffer and refill with silence
	if (pAudioClient && pRenderClient) {
		bBlanked = true;
		if (bStreamStarted) {
			pAudioClient->Stop();
			pAudioClient->Reset();
			WasapiPrefill();
			pAudioClient->Start();
		} else {
			pAudioClient->Reset();
		}
	}

	return 0;
}

// dn: the buffer kept topped up (owner 2026-11-25). Netplay runs each frame on its own steady schedule (run.cpp
// RunPacePresent), so the sound is made exactly at the game's pace and nothing refilled what the card's own clock or a
// smoothed hold (8 frames 1/8 late) took: the buffer ran down to ~10 ms before each write and now and then out - a tear
// (measured, tools/netsim.js: 4 and 11 times in 105 s). Each frame's sound is now stretched or squeezed by at most 0.5%
// (a pitch change nobody hears) to keep about two frames queued before each write. The game's frames, input and picture
// are untouched: only how many samples a frame's sound becomes.
// A frame the game didn't play (waiting for the peer: run.cpp fills it with the last sample held) writes nothing while
// there's enough queued, and the rate control makes it up; else it fades to silence and the next frame fades in, no click.
extern bool bDnNet;
bool bDnSoundGap = false;	// run.cpp: this frame's sound is a filler, the game waited
// dn_netplay.cpp: a spectator jumped frames to catch up (2026-11-26: heard as a break while watching): the sound already
// queued ends where it ended and this frame's starts somewhere else. The last sample written fades to silence and this
// frame fades in, as after a wait, instead of the two meeting in a click. Players' frames never set it.
bool bDnSoundJump = false;
static INT16 nDrcLastL = 0, nDrcLastR = 0;	// the last sample written, for that fade
double dDnDrcTarget = 2.0;	// frames of sound the rate control keeps queued (--snd-target, tests)
// The sound queue in a match (owner 2026-11-30, "A"; dn_netplay.cpp sets it, on unless --snd-fill 0). The side that
// waited at the start pays the frames it is ahead back in holds over the first seconds, each a frame of sound the card
// plays from the queue; the control put back 4 samples a frame, and the queue reached the floor 10-13 s in: the tear four
// matches had there (11-30, the waiting side only, its lowest 155-179 samples). Now: topped up with silence when GGPO says
// the match runs and when the queue ran dry, waited frames keep it at its target, and the control is twice as quick
// (1%: 8 samples a frame, what DrcFit puts at quiet points). netsim, 1P waiting 1.5 s and holding every 11 s, 60 s twice:
// writes under 10 ms 1P 133 -> 0, 2P 322 -> 61 (the first 5 s only), queue empty 20 -> 0; the queue at its target
// sooner, the same delay once there.
bool bDnSndFill = false;
bool bDnSndTopUp = false;	// dn_netplay.cpp: GGPO says the match runs
// The match's first seconds (owner 2026-11-30): the side ahead at the start pays it back in holds, one every 10 frames,
// faster than the control can put sound back (0.2.113 still had writes under 10 ms in the first 5 s, the late side in
// netsim). So a frame more is kept queued for 10 s after the start, then the target goes back to 2 over 5 s (2.7
// samples a frame, DrcFit's quiet points). The delay is the usual one from 15 s on.
bool bDnSndStart = false;
// The quiet band (owner 2026-12-01, "Fightcade 100, ours 90-95"): Fightcade writes every frame's sound as it is. The control
// here moved a sample in or out about 7 times a second with the queue already at its target, chasing the level reading's
// own wobble (the card takes 10 ms at a time). Now, once the queue is within 0.15 frame of the target, each frame goes out
// untouched until it strays 0.4 frame away (a hold, a drift), and the control brings it back as before.
bool bDnSndBand = false;
static bool bDrcInBand = false;
static int nDnSndSinceRun = -1;	// writes since GGPO said the match runs (-1: not yet)
FILE* pDnSoundLog = NULL;	// --sound-log (dn_netplay.cpp opens it): per write, the queue, its smoothed level, samples out - in, the ratio

// dn: the sound check (owner 2026-11-25: music breaking reported, nothing showed on the dev PC): what each write found and
// did - the buffer empty (the card played silence before it: a tear) or under ~10 ms, a waited frame faded to silence, a
// frame squeezed into the little room left. Integer adds on a write that has read the padding already; dn_netplay.cpp
// takes and clears them once a second (DnAudioTake) and tells the lobby only a second that had any.
static int nDnAudEmpty = 0, nDnAudLow = 0, nDnAudFade = 0, nDnAudSqueeze = 0;
static UINT32 nDnAudMinPad = ~0u;	// the lowest queue a write found this second (samples)
void DnAudioTake(int* pEmpty, int* pLow, int* pFade, int* pSqueeze, int* pMinPad)
{
	*pEmpty = nDnAudEmpty; *pLow = nDnAudLow; *pFade = nDnAudFade; *pSqueeze = nDnAudSqueeze;
	*pMinPad = nDnAudMinPad == ~0u ? -1 : (int)nDnAudMinPad;
	nDnAudEmpty = nDnAudLow = nDnAudFade = nDnAudSqueeze = 0;
	nDnAudMinPad = ~0u;
}
// which output plays (DirectSound when WASAPI couldn't start: none of the above is counted then) and its buffer, in samples
bool DnAudioInfo(UINT32* pBuffer, UINT32* pTarget)
{
	*pBuffer = nBufferFrames; *pTarget = nTargetFrames;
	return pAudioClient != NULL;
}
// the sound check (2026-11-30): frames whose sound was, sample for sample, the frame before's again (not silence). The
// game's own frames never repeat like that; a stale buffer written twice does, heard as tearing (the owner's recording
// of a match had a frame's sound twice, then a jump, about every 3 frames)
int nDnAudRepeat = 0;
static INT16* pDnPrevSeg = NULL;
static INT32 nDnPrevSegLen = 0;
enum { DRC_FADE = 256 };	// samples (5 ms) to fade out to silence or in from it
static INT16* pDrcOut = NULL;
static INT32 nDrcOutMax = 0;
static double dDrcLevel = -1.0, dDrcFrac = 0.0;
// Two frames queued, always. 0.2.105 kept about 2.75 after the queue first ran low (2026-11-29), and taken back the same
// day: on the owner's PC the raise came 48 s in, and five frames were then squeezed (sound cut, heard as tearing; none in
// his eight matches before), as the card's padding reading moves in ~10 ms steps and the higher queue left no room for a
// frame at the top of them; and his sound came ~12 ms later from then on.
static bool bDrcFadeIn = false;

// A frame's sound made n samples long (owner 2026-11-29: "뭉개짐" heard in matches, never in Fightcade, which writes its
// sound as it is). Up to 0.2.106 the whole frame was resampled by linear interpolation whenever n differed from the frame:
// 14-28% of frames in an online match on the owner's PC, each losing a median 2.8 dB (worst 4.1) of what lies above 6 kHz,
// unevenly from frame to frame. Now each sample to lose or add goes at the quietest point of its share of the frame (the
// smallest step across it, both channels), every other sample as it was; the first and last stay, so frames still join
// where they met. As many samples as before, so the queue behaves as before. A big squeeze (the buffer nearly full, more
// than DRC_EDITS) still resamples.
enum { DRC_EDITS = 8 };
static void DrcFit(const INT16* in, INT32 seg, INT16* out, INT32 n)
{
	const INT32 d = n - seg, k = d < 0 ? -d : d;
	if (k == 0) { memcpy(out, in, seg * 2 * sizeof(INT16)); return; }
	if (k > DRC_EDITS || seg < 4 * (DRC_EDITS + 1)) {
		for (INT32 j = 0; j < n; j++) {	// linear, first and last samples kept
			const double x = n > 1 ? (double)j * (seg - 1) / (n - 1) : 0.0;
			const INT32 i = (INT32)x, i1 = i + 1 < seg ? i + 1 : i;
			const double f = x - i;
			for (int c = 0; c < 2; c++) out[j * 2 + c] = (INT16)(in[i * 2 + c] + (in[i1 * 2 + c] - in[i * 2 + c]) * f);
		}
		return;
	}
	INT32 at[DRC_EDITS];
	for (INT32 e = 0; e < k; e++) {	// the quietest point in each k-th of the frame, away from its ends
		const INT32 lo = 1 + e * (seg - 2) / k, hi = 1 + (e + 1) * (seg - 2) / k;
		INT32 best = lo, bestCost = 0x7fffffff;
		for (INT32 i = lo; i < hi; i++) {
			const INT32 cost = d < 0 ? abs(in[(i + 1) * 2] - in[(i - 1) * 2]) + abs(in[(i + 1) * 2 + 1] - in[(i - 1) * 2 + 1])	// dropping i: i-1 meets i+1
			                         : abs(in[(i + 1) * 2] - in[i * 2]) + abs(in[(i + 1) * 2 + 1] - in[i * 2 + 1]);	// repeating i: i, i, then i+1
			if (cost < bestCost) { bestCost = cost; best = i; }
		}
		at[e] = best;
	}
	INT32 j = 0, e = 0;
	for (INT32 i = 0; i < seg; i++) {
		if (e < k && i == at[e]) {
			e++;
			if (d < 0) continue;	// dropped
			out[j * 2] = in[i * 2]; out[j * 2 + 1] = in[i * 2 + 1]; j++;	// repeated
		}
		out[j * 2] = in[i * 2]; out[j * 2 + 1] = in[i * 2 + 1]; j++;
	}
}

static HRESULT WasapiWriteFrames(const INT16* pSrc, INT32 nFrames)
{
	BYTE* pData = NULL;
	HRESULT hr = pRenderClient->GetBuffer(nFrames, &pData);
	if (FAILED(hr)) {
		return hr;
	}

	WasapiConvert(pData, pSrc, nFrames);

	return pRenderClient->ReleaseBuffer(nFrames, 0);
}

// Write the seg in nAudNextSound to the device
static HRESULT WasapiWriteSeg()
{
	if (!bDnNet) {
		return WasapiWriteFrames(nAudNextSound, nAudSegLen);
	}

	UINT32 nPadding = 0;
	if (FAILED(pAudioClient->GetCurrentPadding(&nPadding))) {
		nPadding = nAudSegLen * 2;
	}
	// the match's start: the queue starts near empty (the boot and the connection played the first fill out),
	// and the control alone took 10-15 s to bring it up, so a hold in that time tore the sound (owner 2026-11-30, 11-13 s in).
	// Silence up to the target when GGPO says the match runs, while its sound is only starting; and when the queue ran dry
	// (the card is playing silence already): one gap, not seconds of near-empty writes tearing again and again.
	if (bDnSndTopUp && bDnSndStart) nDnSndSinceRun = 0;
	const double dTarget = dDnDrcTarget + (nDnSndSinceRun < 0 || nDnSndSinceRun >= 900 ? 0.0 : nDnSndSinceRun < 600 ? 1.0 : (900 - nDnSndSinceRun) / 300.0);
	if (nDnSndSinceRun >= 0 && nDnSndSinceRun < 900) nDnSndSinceRun++;
	if (bDnSndFill && (bDnSndTopUp || nPadding == 0) && nPadding < (UINT32)(nAudSegLen * dTarget)) {
		bDnSndTopUp = false;
		BYTE* pData = NULL;
		const UINT32 nAdd = (UINT32)(nAudSegLen * dTarget) - nPadding;
		if (nPadding + nAdd + nAudSegLen <= nBufferFrames && SUCCEEDED(pRenderClient->GetBuffer(nAdd, &pData)) && SUCCEEDED(pRenderClient->ReleaseBuffer(nAdd, AUDCLNT_BUFFERFLAGS_SILENT))) { nPadding += nAdd; dDrcLevel = nPadding; }
	}
	dDrcLevel = dDrcLevel < 0 ? nPadding : dDrcLevel + (nPadding - dDrcLevel) * 0.05;	// smoothed: the reading moves in the card's ~10 ms steps
	if (bDnSoundGap) {
		bDnSoundGap = false;
		if (nPadding > (UINT32)(nAudSegLen * (bDnSndFill ? dTarget : dTarget - 0.5))) {
			return S_OK;
		}
		if (!bDrcFadeIn) nDnAudFade++;	// the sound check: once a break, however many frames it waits
		for (INT32 i = 0; i < nAudSegLen; i++) {	// the held sample, down to silence
			const INT32 g = i < DRC_FADE ? DRC_FADE - i : 0;
			nAudNextSound[i * 2 + 0] = (INT16)(nAudNextSound[i * 2 + 0] * g / DRC_FADE);
			nAudNextSound[i * 2 + 1] = (INT16)(nAudNextSound[i * 2 + 1] * g / DRC_FADE);
		}
		bDrcFadeIn = true;
		return WasapiWriteFrames(nAudNextSound, nAudSegLen);
	}

	if (bDnSoundJump) {
		bDnSoundJump = false;
		if (!bDrcFadeIn && nBufferFrames - nPadding > (UINT32)DRC_FADE * 2) {	// a wait's fade already went to silence: nothing to fade
			INT16 tail[DRC_FADE * 2];
			for (INT32 i = 0; i < DRC_FADE; i++) {
				tail[i * 2 + 0] = (INT16)(nDrcLastL * (DRC_FADE - i) / DRC_FADE);
				tail[i * 2 + 1] = (INT16)(nDrcLastR * (DRC_FADE - i) / DRC_FADE);
			}
			if (SUCCEEDED(WasapiWriteFrames(tail, DRC_FADE))) nPadding += DRC_FADE;
		}
		bDrcFadeIn = true;
	}

	if (nDnPrevSegLen != nAudSegLen) { free(pDnPrevSeg); pDnPrevSeg = (INT16*)calloc(nAudSegLen * 2, sizeof(INT16)); nDnPrevSegLen = pDnPrevSeg ? nAudSegLen : 0; }
	if (pDnPrevSeg) {
		if (!memcmp(pDnPrevSeg, nAudNextSound, nAudSegLen * 2 * sizeof(INT16))) {
			for (INT32 i = 0; i < nAudSegLen * 2; i++) if (nAudNextSound[i] != nAudNextSound[0]) { nDnAudRepeat++; break; }	// a held level is no repeat
		}
		memcpy(pDnPrevSeg, nAudNextSound, nAudSegLen * 2 * sizeof(INT16));
	}
	if (nPadding == 0) nDnAudEmpty++;	// the sound check: while it plays (a wait's own run-down is the fade above)
	else if (nPadding < (UINT32)nAudSegLen * 3 / 5) nDnAudLow++;
	if (nPadding < nDnAudMinPad) nDnAudMinPad = nPadding;

	const double dGain = bDnSndFill ? 0.01 : 0.005;
	double dRatio = 1.0 + dGain * (nAudSegLen * dTarget - dDrcLevel) / nAudSegLen;
	if (dRatio > 1.0 + dGain) dRatio = 1.0 + dGain;
	if (dRatio < 1.0 - dGain) dRatio = 1.0 - dGain;
	if (bDnSndBand) {
		const double dOff = fabs(nAudSegLen * dTarget - dDrcLevel) / nAudSegLen;	// frames from the target
		if (dOff < 0.15) bDrcInBand = true; else if (dOff > 0.4) bDrcInBand = false;
		if (bDrcInBand) { dRatio = 1.0; dDrcFrac = 0.0; }
	}
	const double dWant = nAudSegLen * dRatio + dDrcFrac;
	INT32 nOut = (INT32)dWant;
	dDrcFrac = dWant - nOut;
	if (nOut > (INT32)(nBufferFrames - nPadding)) { nOut = (INT32)(nBufferFrames - nPadding); nDnAudSqueeze++; }	// never more than fits
	if (nOut < 1) return S_OK;
	if (pDnSoundLog) fprintf(pDnSoundLog, "%u %.0f %d %.5f\n", nPadding, dDrcLevel, nOut - nAudSegLen, dRatio);

	if (nDrcOutMax < nOut) {
		free(pDrcOut);
		nDrcOutMax = nAudSegLen * 2;
		pDrcOut = (INT16*)malloc(nDrcOutMax * 2 * sizeof(INT16));
		if (pDrcOut == NULL) {
			nDrcOutMax = 0;
			return WasapiWriteFrames(nAudNextSound, nAudSegLen);
		}
	}
	DrcFit(nAudNextSound, nAudSegLen, pDrcOut, nOut);
	if (bDrcFadeIn) {
		bDrcFadeIn = false;
		for (INT32 j = 0; j < nOut && j < DRC_FADE; j++) {
			pDrcOut[j * 2 + 0] = (INT16)(pDrcOut[j * 2 + 0] * j / DRC_FADE);
			pDrcOut[j * 2 + 1] = (INT16)(pDrcOut[j * 2 + 1] * j / DRC_FADE);
		}
	}
	nDrcLastL = pDrcOut[nOut * 2 - 2]; nDrcLastR = pDrcOut[nOut * 2 - 1];

	return WasapiWriteFrames(pDrcOut, nOut);
}

// Called continuously by the run loop: blocks until there's room for at least one
// seg of sound, then runs the emulation for each free seg (drawing only the last one,
// unless bAlwaysDrawFrames) - same pacing model as the DirectSound plugin.
static int WasapiSoundCheck()
{
	if (nAudNextSound == NULL) {
		return 1;
	}

	if (bDeviceLost) {
		DWORD nNow = timeGetTime();

		if (nNow - nLastReopenTry >= 1000) {
			nLastReopenTry = nNow;
			if (WasapiReopen() == 0) {
				bDeviceLost = false;
#ifdef PRINT_DEBUG_INFO
				bprintf(0, _T("*** WASAPI: audio device reopened.\n"));
#endif
				return 0;
			}
		}

		// No device: keep the emulation running at roughly the right speed, without sound
		DWORD nFrameMs = 100000 / (nWasapiFps ? nWasapiFps : 6000);
		if (nNow - nLostLastFrame < nFrameMs) {
			Sleep(1);
			return 0;
		}
		nLostLastFrame += nFrameMs;
		if (nNow - nLostLastFrame > nFrameMs * 4) nLostLastFrame = nNow;	// don't try to catch up forever

		WasapiGetNextSound(true);
		return 0;
	}

	if (pAudioClient == NULL || pRenderClient == NULL) {
		return 1;
	}

	if (!bAudPlaying) {
		return 1;
	}

	UINT32 nPadding = 0;
	HRESULT hr = pAudioClient->GetCurrentPadding(&nPadding);
	if (FAILED(hr)) {
		if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_RESOURCES_INVALIDATED) {
			WasapiDeviceLost();
		}
		return 1;
	}

	INT32 nFree = (INT32)nTargetFrames - (INT32)nPadding;

	if (nFree < nAudSegLen) {
		// Buffer is full enough - wait for the device to consume some
		if (bEventDriven) {
			// Event fires once per device period (~10ms); bail out after a while so the UI stays responsive
			DWORD nWait = WaitForSingleObject(hWasapiEvent, 200);
#ifdef PRINT_DEBUG_INFO
			if (nWait == WAIT_TIMEOUT) {
				bprintf(0, _T("*** WASAPI playback notification timeout.\n"));
			}
#else
			(void)nWait;
#endif
		} else {
			Sleep(1);
		}
		return 0;
	}

	INT32 nSegs = nFree / nAudSegLen;

	bBlanked = false;

	for (INT32 i = 0; i < nSegs; i++) {
		// get more sound into nAudNextSound
		WasapiGetNextSound((i == nSegs - 1) || bAlwaysDrawFrames);	// If this is the last seg of sound, draw the graphics (frameskipping)

		if (nAudNextSound == NULL || pRenderClient == NULL) {
			// sound was shut down from inside the callback
			return 1;
		}

		if (nAudDSPModule[WASAPI_PLUGIN] & 1) {
			if (bRunPause)
				AudWriteSilence();
			else
				DspDo(nAudNextSound, nAudSegLen);
		}

		hr = WasapiWriteSeg();
		if (FAILED(hr)) {
			if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_RESOURCES_INVALIDATED) {
				WasapiDeviceLost();
			}
			// AUDCLNT_E_BUFFER_TOO_LARGE: the callback blanked/refilled the buffer, just drop this seg
			return 0;
		}

		if (bBlanked) {
			// buffer was flushed & re-primed from inside the callback (frame step etc.), start over
			bBlanked = false;
			break;
		}
	}

	return 0;
}

static int WasapiExit()
{
	DspExit();

	WasapiReleaseStream();

	if (hWasapiEvent) {
		CloseHandle(hWasapiEvent);
		hWasapiEvent = NULL;
	}

	if (nAudNextSound) {
		free(nAudNextSound);
		nAudNextSound = NULL;
	}

	WasapiGetNextSound = NULL;

	bDeviceLost = false;
	nBufferFrames = 0;
	nTargetFrames = 0;
	szDeviceName[0] = 0;

	return 0;
}

static int WasapiInit()
{
	if (nAudSampleRate[WASAPI_PLUGIN] <= 0) {
		return 1;
	}

	if (FAILED(nCOMInit)) {
		return 1;
	}

	nWasapiFps = nAppVirtualFps;

	// Calculate the Seg Length (round to nearest sample)
	nAudSegLen = (nAudSampleRate[WASAPI_PLUGIN] * 100 + (nWasapiFps >> 1)) / nWasapiFps;
	nAudAllocSegLen = nAudSegLen << 2;

	bDeviceLost = false;
	bStreamStarted = false;

	hWasapiEvent = CreateEvent(NULL, FALSE, FALSE, NULL);			// auto-reset
	if (hWasapiEvent == NULL) {
		return 1;
	}

	if (WasapiOpenStream()) {
		WasapiExit();
		return 1;
	}

	// Note: +2 is a hacky work-around for crashy Midway games (mk2, etc) via Kaillera (same as DirectSound)
	nAudNextSound = (INT16*)malloc(nAudSegLen << (2 + 2));		// The next sound block to put in the stream
	if (nAudNextSound == NULL) {
		WasapiExit();
		return 1;
	}
	AudWriteSilence();

	WasapiSetCallback(NULL);

	DspInit();

	return 0;
}

static int WasapiPlay()
{
	if (bDeviceLost) {
		// will be started when the device comes back
		WasapiSetVolume();
		return 0;
	}

	if (pAudioClient == NULL) {
		return 1;
	}

	if (nAudNextSound) {
		AudWriteSilence();
	}

	WasapiSetVolume();

	if (bStreamStarted) {
		pAudioClient->Stop();
		bStreamStarted = false;
	}
	pAudioClient->Reset();

	if (WasapiStartStream()) {
		return 1;
	}

	return 0;
}

static int WasapiStop()
{
	if (!bAudOkay) {
		return 1;
	}

	if (pAudioClient && bStreamStarted) {
		pAudioClient->Stop();
		pAudioClient->Reset();
	}
	bStreamStarted = false;

	return 0;
}

static int WasapiSetVolume()
{
	// Same curve as the XAudio2 plugin, volume > 100% is allowed (samples are clipped)
	if (nAudVolume == 10000) {
		fWasapiVol = 1.0f;
	} else if (nAudVolume <= 0) {
		fWasapiVol = 0.0f;
	} else {
		fWasapiVol = (float)(((double)nAudVolume / 10000) * ((double)nAudVolume / 10000));
	}

	return 1; // 1 succeeds here (as XAudio2).
}

static int WasapiGetSettings(InterfaceInfo* pInfo)
{
	TCHAR szString[MAX_PATH] = _T("");

	if (bDeviceLost) {
		_sntprintf(szString, MAX_PATH, _T("Audio device lost, waiting for it to return"));
		IntInfoAddStringModule(pInfo, szString);
		return 0;
	}

	if (szDeviceName[0]) {
		_sntprintf(szString, MAX_PATH, _T("Device: %s"), szDeviceName);
		IntInfoAddStringModule(pInfo, szString);
	}

	_sntprintf(szString, MAX_PATH, _T("Shared mode, %s, %s"),
		bEventDriven ? _T("event driven") : _T("polled"),
		bAutoConvert ? _T("converted by Windows") : _T("converted to device mix format"));
	IntInfoAddStringModule(pInfo, szString);

	if (nAudSampleRate[WASAPI_PLUGIN] > 0) {
		_sntprintf(szString, MAX_PATH, _T("Audio is delayed by approx. %ims (device buffer %ims)"),
			(int)((INT64)nTargetFrames * 1000 / nAudSampleRate[WASAPI_PLUGIN]),
			(int)((INT64)nBufferFrames * 1000 / nAudSampleRate[WASAPI_PLUGIN]));
		IntInfoAddStringModule(pInfo, szString);
	}

	return 0;
}

struct AudOut AudOutWASAPI = { WasapiBlankSound, WasapiSoundCheck, WasapiInit, WasapiSetCallback, WasapiPlay, WasapiStop, WasapiExit, WasapiSetVolume, WasapiGetSettings, _T("WASAPI audio output") };
