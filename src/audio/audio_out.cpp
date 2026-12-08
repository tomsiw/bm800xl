//
// audio_out.cpp
//
// Audio output for the bare-metal Atari XL/XE emulator: the kernel side of the
// interface in src/port/audio_out.h.
//
// The emulation core produces signed 16-bit PCM, one emulated frame at a time.
// It can be sent to HDMI, to the 3.5 mm jack through the PWM audio device, or
// to both.  Each route has its own Circle queue and DMA stream; this file is
// the fan-out between the emulator's single stream and those devices.
//
#include "../port/audio_out.h"

#include <circle/interrupt.h>
#include <circle/new.h>
#include <circle/sound/hdmisoundbasedevice.h>
#include <circle/sound/pwmsoundbasedevice.h>
#include <circle/synchronize.h>
#include <circle/timer.h>
#include <circle/types.h>
#include <circle/util.h>

#include <assert.h>

namespace
{

enum
{
	AudioChunkWords		= 384,		// 32-bit words per DMA chunk
	AudioQueueMsecs		= 35,		// size of Circle's output queue
	AudioZeroChunkBytes	= 256,		// silence is fed in chunks of this size
	AudioGainChunkBytes	= 512,		// attenuation is applied in chunks of this size
	AudioCancelTimeout	= CLOCKHZ	// how long close() waits for the DMA
};

/*
 * Common producer side of an output route.
 *
 * Everything above the hardware queue is shared: volume, muting, silence
 * padding and the whole-frame bookkeeping.  The derived class only supplies the
 * queue and the actual write, which differ between HDMI and PWM.
 */
class CAtariAudioOutput
{
public:
	CAtariAudioOutput (unsigned nChannels);
	virtual ~CAtariAudioOutput (void) { }

	/// \return Stream bytes that write() accepts right now
	unsigned FreeBytes (void);

	/// \param pData Stream samples (signed 16-bit, interleaved)
	/// \param nCount Size in bytes
	/// \return Number of bytes taken, which is a whole number of frames
	unsigned WriteStream (const void *pData, unsigned nCount);

	/// \brief Pushes COUNT bytes of digital silence
	/// \note Stops early when the queue is full; never waits
	void PadSilence (unsigned nCount);

	void SetMuted (boolean bMuted)	{ m_bMuted = bMuted; }

	/// Output gain, 0..256 with 256 meaning "as loud as the emulation produces".
	void SetGain (unsigned nGain)	{ m_nGain = nGain > 256 ? 256 : nGain; }

	virtual unsigned GetQueueSizeFrames (void) = 0;
	virtual boolean StartStream (void) = 0;
	virtual boolean IsActive (void) const = 0;
	virtual void Cancel (void) = 0;
	virtual void Destroy (void) = 0;

protected:
	virtual unsigned DeviceFreeFrames (void) = 0;
	virtual int DeviceWrite (const void *pData, unsigned nCount) = 0;

private:
	unsigned WriteSilence (unsigned nCount);

protected:
	unsigned	m_nChannels;	// channels of the emulated stream: 1 or 2

private:
	boolean		m_bMuted;
	unsigned	m_nGain;	/* 0..256, 256 = passthrough */
};

CAtariAudioOutput::CAtariAudioOutput (unsigned nChannels)
:	m_nChannels (nChannels),
	m_bMuted (FALSE),
	m_nGain (256)
{
}

unsigned CAtariAudioOutput::FreeBytes (void)
{
	// Space left in Circle's queue, in whole frames.  A partial frame would break
	// the channel interleaving of everything written after it.
	unsigned nFrameSize = m_nChannels * sizeof (s16);
	return DeviceFreeFrames () * nFrameSize;
}

unsigned CAtariAudioOutput::WriteStream (const void *pData, unsigned nCount)
{
	if (m_bMuted)
	{
		// Silence of the same length, not a dropped write.  The queue is what
		// the emulator is paced against, so it must keep moving.
		return WriteSilence (nCount);
	}

	if (m_nGain >= 256)
	{
		/* Full volume: the buffer goes out untouched, which is the usual case. */
		int nResult = DeviceWrite (pData, nCount);
		return nResult > 0 ? (unsigned) nResult : 0;
	}

	// Attenuation, applied here rather than in the emulation core.  The core's
	// own volume has to be set by re-initialising POKEY's mixer, and doing that
	// while the machine runs resets the serial timing the cassette loads through.
	static s16 Buffer[AudioGainChunkBytes / sizeof (s16)];

	const s16 *pSource = (const s16 *) pData;
	unsigned nDone = 0;
	int nResult = 0;

	while (nDone < nCount)
	{
		const s16 *pChunk = pSource + nDone / sizeof (s16);

		unsigned nChunk = nCount - nDone;
		if (nChunk > sizeof Buffer)
		{
			nChunk = (unsigned) sizeof Buffer;
		}

		/* Whole frames only, so the channels cannot slip against each other. */
		nChunk -= nChunk % (m_nChannels * sizeof (s16));
		if (nChunk == 0)
		{
			break;
		}

		unsigned nSamples = nChunk / sizeof (s16);
		for (unsigned i = 0; i < nSamples; i++)
		{
			Buffer[i] = (s16) (((int) pChunk[i] * (int) m_nGain) / 256);
		}

		nResult = DeviceWrite (Buffer, nSamples * sizeof (s16));
		if (nResult <= 0)
		{
			break;
		}

		nDone += (unsigned) nResult;
	}

	return nDone;
}

unsigned CAtariAudioOutput::WriteSilence (unsigned nCount)
{
	// Bounded chunks, so a caller offering more than fits is not held up; the
	// size is a whole number of frames for both channel counts.
	static const u8 ZeroPCM[AudioZeroChunkBytes] = { };

	unsigned nDone = 0;

	while (nDone < nCount)
	{
		unsigned nChunk = nCount - nDone;
		if (nChunk > sizeof ZeroPCM)
		{
			nChunk = (unsigned) sizeof ZeroPCM;
		}

		int nResult = DeviceWrite (ZeroPCM, nChunk);
		if (nResult <= 0)
		{
			break;
		}

		nDone += (unsigned) nResult;
	}

	return nDone;
}

void CAtariAudioOutput::PadSilence (unsigned nCount)
{
	static const u8 ZeroPCM[AudioZeroChunkBytes] = { };

	unsigned nMaxChunk = (unsigned) sizeof ZeroPCM;

	while (nCount > 0)
	{
		unsigned nChunk = nCount < nMaxChunk ? nCount : nMaxChunk;

		unsigned nWritten = WriteStream (ZeroPCM, nChunk);
		if (nWritten == 0)
		{
			break;
		}

		nCount -= nWritten;
	}
}

//
// HDMI output
//

class CAtariHDMIAudioOutput : public CAtariAudioOutput
{
public:
	CAtariHDMIAudioOutput (CInterruptSystem *pInterrupt, unsigned nSampleRate,
			       unsigned nChannels);

	boolean StartStream (void) override;

	unsigned GetQueueSizeFrames (void) override	{ return m_Device.GetQueueSizeFrames (); }
	boolean IsActive (void) const override		{ return m_Device.IsActive (); }
	void Cancel (void) override			{ m_Device.Cancel (); }
	void Destroy (void) override			{ this->~CAtariHDMIAudioOutput (); }

private:
	unsigned DeviceFreeFrames (void) override;
	int DeviceWrite (const void *pData, unsigned nCount) override;

	CHDMISoundBaseDevice m_Device;
};

CAtariHDMIAudioOutput::CAtariHDMIAudioOutput (CInterruptSystem *pInterrupt,
					      unsigned nSampleRate, unsigned nChannels)
:	CAtariAudioOutput (nChannels),
	m_Device (pInterrupt, nSampleRate, AudioChunkWords)
{
}

boolean CAtariHDMIAudioOutput::StartStream (void)
{
	if (!m_Device.AllocateQueue (AudioQueueMsecs))
	{
		return FALSE;
	}

	m_Device.SetWriteFormat (SoundFormatSigned16, m_nChannels);
	return m_Device.Start ();
}

unsigned CAtariHDMIAudioOutput::DeviceFreeFrames (void)
{
	unsigned nUsed = m_Device.GetQueueFramesAvail ();
	unsigned nSize = m_Device.GetQueueSizeFrames ();
	return nSize > nUsed ? nSize - nUsed : 0;
}

int CAtariHDMIAudioOutput::DeviceWrite (const void *pData, unsigned nCount)
{
	return m_Device.Write (pData, nCount);
}

//
// 3.5 mm jack output, through the PWM audio device
//

class CAtariPWMAudioOutput : public CAtariAudioOutput
{
public:
	CAtariPWMAudioOutput (CInterruptSystem *pInterrupt, unsigned nSampleRate,
			      unsigned nChannels);

	boolean StartStream (void) override;

	unsigned GetQueueSizeFrames (void) override	{ return m_Device.GetQueueSizeFrames (); }
	boolean IsActive (void) const override		{ return m_Device.IsActive (); }
	void Cancel (void) override			{ m_Device.Cancel (); }
	void Destroy (void) override			{ this->~CAtariPWMAudioOutput (); }

private:
	unsigned DeviceFreeFrames (void) override;
	int DeviceWrite (const void *pData, unsigned nCount) override;

	CPWMSoundBaseDevice m_Device;
};

CAtariPWMAudioOutput::CAtariPWMAudioOutput (CInterruptSystem *pInterrupt,
					    unsigned nSampleRate, unsigned nChannels)
:	CAtariAudioOutput (nChannels),
	m_Device (pInterrupt, nSampleRate, AudioChunkWords)
{
}

boolean CAtariPWMAudioOutput::StartStream (void)
{
	if (!m_Device.AllocateQueue (AudioQueueMsecs))
	{
		return FALSE;
	}

	m_Device.SetWriteFormat (SoundFormatSigned16, m_nChannels);
	return m_Device.Start ();
}

unsigned CAtariPWMAudioOutput::DeviceFreeFrames (void)
{
	unsigned nUsed = m_Device.GetQueueFramesAvail ();
	unsigned nSize = m_Device.GetQueueSizeFrames ();
	return nSize > nUsed ? nSize - nUsed : 0;
}

int CAtariPWMAudioOutput::DeviceWrite (const void *pData, unsigned nCount)
{
	return m_Device.Write (pData, nCount);
}

//
// Sink lifetime and routing
//

u8 s_HDMIMemory[sizeof (CAtariHDMIAudioOutput)]
	__attribute__ ((aligned (alignof (CAtariHDMIAudioOutput))));
u8 s_PWMMemory[sizeof (CAtariPWMAudioOutput)]
	__attribute__ ((aligned (alignof (CAtariPWMAudioOutput))));

CAtariAudioOutput *s_pOutput[2];
unsigned s_nOutputCount = 0;

/* The volume the settings asked for, 0..100. */
static unsigned s_nGainPercent = 100;
CInterruptSystem *s_pInterrupt;

/* 0 = HDMI, 1 = jack, 2 = both.  Selected before the sink is opened. */
static int s_nOutputMode = 0;

unsigned s_nChannels = 0;

CAtariAudioOutput *AddOutput (CAtariAudioOutput *pOutput)
{
	if (pOutput == 0 || s_nOutputCount >= 2)
	{
		return 0;
	}

	pOutput->SetGain (s_nGainPercent * 256 / 100);

	if (!pOutput->StartStream ())
	{
		pOutput->Destroy ();
		return 0;
	}

	s_pOutput[s_nOutputCount++] = pOutput;
	return pOutput;
}

void SinkClose (audio_sink_t *pSelf)
{
	(void) pSelf;

	while (s_nOutputCount > 0)
	{
		CAtariAudioOutput *pOutput = s_pOutput[--s_nOutputCount];

		pOutput->Cancel ();

		// Cancel() takes effect after the chunk that is being played at the
		// time, and the destructor insists that the DMA has really stopped.
		unsigned nStart = CTimer::GetClockTicks ();
		while (   pOutput->IsActive ()
		       && CTimer::GetClockTicks () - nStart < AudioCancelTimeout)
		{
		}

		pOutput->Destroy ();
	}
}

unsigned SinkOpen (audio_sink_t *pSelf, unsigned nSampleRate,
		   unsigned nChannels, unsigned nSampleSize)
{
	if (s_pInterrupt == 0 || nSampleRate == 0 || nSampleSize != 2
	    || (nChannels != 1 && nChannels != 2))
	{
		return 0;
	}

	// Opening an open device replaces it: the sample rate and the channel
	// count are compiled into the hardware configuration.
	SinkClose (pSelf);

	s_nChannels = nChannels;

	if (s_nOutputMode == 0 || s_nOutputMode == 2)
	{
		AddOutput (new (s_HDMIMemory) CAtariHDMIAudioOutput (
			s_pInterrupt, nSampleRate, nChannels));
	}

	if (s_nOutputMode == 1 || s_nOutputMode == 2)
	{
		AddOutput (new (s_PWMMemory) CAtariPWMAudioOutput (
			s_pInterrupt, nSampleRate, nChannels));
	}

	if (s_nOutputCount == 0)
	{
		return 0;
	}

	// The shortest queue is the one the emulator may fill; with both outputs
	// this keeps neither route ahead of the other.
	unsigned nFrames = s_pOutput[0]->GetQueueSizeFrames ();
	for (unsigned i = 1; i < s_nOutputCount; i++)
	{
		unsigned nOther = s_pOutput[i]->GetQueueSizeFrames ();
		if (nOther < nFrames)
		{
			nFrames = nOther;
		}
	}

	return nFrames;
}

unsigned SinkFreeBytes (audio_sink_t *pSelf)
{
	(void) pSelf;

	if (s_nOutputCount == 0)
	{
		return 0;
	}

	unsigned nFree = s_pOutput[0]->FreeBytes ();
	for (unsigned i = 1; i < s_nOutputCount; i++)
	{
		unsigned nOther = s_pOutput[i]->FreeBytes ();
		if (nOther < nFree)
		{
			nFree = nOther;
		}
	}

	return nFree;
}

unsigned SinkWrite (audio_sink_t *pSelf, const void *pData, unsigned nCount)
{
	(void) pSelf;

	if (s_nOutputCount == 0 || pData == 0 || nCount == 0)
	{
		return 0;
	}

	unsigned nFrameSize = s_nChannels * sizeof (s16);
	unsigned nWrite = nCount - nCount % nFrameSize;

	for (unsigned i = 0; i < s_nOutputCount; i++)
	{
		unsigned nFree = s_pOutput[i]->FreeBytes ();
		if (nFree < nWrite)
		{
			nWrite = nFree;
		}
	}

	nWrite -= nWrite % nFrameSize;
	if (nWrite == 0)
	{
		return 0;
	}

	unsigned nDone = nWrite;
	for (unsigned i = 0; i < s_nOutputCount; i++)
	{
		unsigned nWritten = s_pOutput[i]->WriteStream (pData, nWrite);
		if (nWritten < nDone)
		{
			nDone = nWritten;
		}
	}

	return nDone;
}

void SinkPadSilence (audio_sink_t *pSelf, unsigned nCount)
{
	(void) pSelf;

	for (unsigned i = 0; i < s_nOutputCount; i++)
	{
		s_pOutput[i]->PadSilence (nCount);
	}
}

audio_sink_t s_Sink =
{
	SinkOpen,
	SinkClose,
	SinkFreeBytes,
	SinkWrite,
	SinkPadSilence,
	0
};

}	// namespace

extern "C" audio_sink_t *ATARI_CreateAudioSink (CInterruptSystem *pInterrupt)
{
	if (pInterrupt == 0)
	{
		return 0;
	}

	s_pInterrupt = pInterrupt;
	return &s_Sink;
}

extern "C" void ATARI_AudioSinkSetOutput (audio_sink_t *pSink, int nOutput)
{
	if (pSink == 0 || nOutput < 0 || nOutput > 2)
	{
		return;
	}

	// Stored for the next SinkOpen().  The output is not reconfigured here:
	// changing HDMI routing at runtime is not safe on this hardware.
	s_nOutputMode = nOutput;
}

extern "C" void ATARI_AudioSinkSetMuted (audio_sink_t *pSink, int bMuted)
{
	if (pSink == 0)
	{
		return;
	}

	for (unsigned i = 0; i < s_nOutputCount; i++)
	{
		s_pOutput[i]->SetMuted (bMuted != 0);
	}
}

extern "C" void ATARI_AudioSinkSetVolume (audio_sink_t *pSink, int nVolume)
{
	if (nVolume < 0)
	{
		nVolume = 0;
	}
	if (nVolume > 100)
	{
		nVolume = 100;
	}

	s_nGainPercent = (unsigned) nVolume;

	if (pSink == 0)
	{
		return;
	}

	for (unsigned i = 0; i < s_nOutputCount; i++)
	{
		s_pOutput[i]->SetGain (s_nGainPercent * 256 / 100);
	}
}
