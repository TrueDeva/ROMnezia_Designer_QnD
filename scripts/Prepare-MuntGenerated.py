"""Add a QnD float PCM source to the prepared Munt copy, leaving its ROM path intact."""


def apply_munt_generated(replace):
    """Apply exact source edits using Prepare-Munt.py's (name, old, new) callback."""
    replace("Synth.h", "struct PCMWaveEntry;\n", "struct PCMWaveEntry;\nstruct PatchCache;\n")
    replace("Synth.h", "class Synth {\nfriend class DefaultMidiStreamParser;",
            """struct QndPcmWave {
	Bit16u id;
	const float *samples;
	Bit32u frames;
};

class Synth {
friend class DefaultMidiStreamParser;""")
    replace("Synth.h", "\tBit16s *pcmROMData;\n",
            "\tBit16s *pcmROMData;\n\tbool qndGeneratedPcm;\n")
    replace("Synth.h", "\tbool loadPCMROM(const ROMImage &pcmROMImage);\n",
            """	bool loadPCMROM(const ROMImage &pcmROMImage);
	bool qndOpen(const ROMImage &controlROMImage, const ROMImage *pcmROMImage,
		const QndPcmWave *waves, unsigned int waveCount, Bit32u usePartialCount,
		AnalogOutputMode analogOutputMode);
	bool qndBindGeneratedWaves(const QndPcmWave *waves, unsigned int waveCount);
	bool qndCanPlayGeneratedTimbre(const PatchCache cache[4]) const;
""")
    replace("Synth.h",
            "\tMT32EMU_EXPORT bool open(const ROMImage &controlROMImage, const ROMImage &pcmROMImage, AnalogOutputMode analogOutputMode);\n",
            """	MT32EMU_EXPORT bool open(const ROMImage &controlROMImage, const ROMImage &pcmROMImage, AnalogOutputMode analogOutputMode);

	// The descriptors are consumed during open. Keep their sample arrays at stable
	// addresses and immutable until close or destruction. The caller verifies the
	// generated assets' hashes before giving this method their decoded samples.
	MT32EMU_EXPORT bool qndOpenGenerated(const ROMImage &control, const QndPcmWave *waves,
		unsigned int waveCount, Bit32u partialCount, AnalogOutputMode mode);

	// Copy one complete wave from an open owner PCM ROM for a private parity check.
	// The caller supplies exactly the native wave length.
	MT32EMU_EXPORT bool qndCopyDecodedWave(Bit16u id, float *target, Bit32u frames) const;
""")

    replace("Structures.h", "\tControlROMPCMStruct *controlROMPCMStruct;\n",
            "\tControlROMPCMStruct *controlROMPCMStruct;\n\tconst float *qndGeneratedSamples;\n")
    replace("Synth.cpp", "#include <cstdio>\n", "#include <cfloat>\n#include <cstdio>\n")
    replace("Synth.cpp", '#include "File.h"\n',
            '#include "File.h"\n#include "LA32FloatWaveGenerator.h"\n')
    replace("Synth.cpp", "\tpcmROMData = NULL;\n\tsoundGroupNames = NULL;\n",
            "\tpcmROMData = NULL;\n\tqndGeneratedPcm = false;\n\tsoundGroupNames = NULL;\n")
    replace("Synth.cpp", "\t\tpcmWaves[i].controlROMPCMStruct = &tps[i];\n",
            "\t\tpcmWaves[i].controlROMPCMStruct = &tps[i];\n\t\tpcmWaves[i].qndGeneratedSamples = NULL;\n")
    replace("Synth.cpp", "\treturn false;\n}\n\nbool Synth::initCompressedTimbre",
            "\treturn true;\n}\n\nbool Synth::initCompressedTimbre")
    replace("Synth.cpp",
            """bool Synth::open(const ROMImage &controlROMImage, const ROMImage &pcmROMImage, Bit32u usePartialCount, AnalogOutputMode analogOutputMode) {
	if (opened) {""",
            """bool Synth::open(const ROMImage &controlROMImage, const ROMImage &pcmROMImage, Bit32u usePartialCount, AnalogOutputMode analogOutputMode) {
	return qndOpen(controlROMImage, &pcmROMImage, NULL, 0, usePartialCount, analogOutputMode);
}

bool Synth::qndOpenGenerated(const ROMImage &control, const QndPcmWave *waves, unsigned int waveCount,
		Bit32u usePartialCount, AnalogOutputMode mode) {
	if (opened || getSelectedRendererType() != RendererType_FLOAT || waves == NULL ||
			waveCount == 0 || usePartialCount == 0) {
		return false;
	}
	File *file = control.getFile();
	if (file == NULL || file->getSize() != CONTROL_ROM_SIZE || file->getData() == NULL) {
		return false;
	}
	return qndOpen(control, NULL, waves, waveCount, usePartialCount, mode);
}

bool Synth::qndBindGeneratedWaves(const QndPcmWave *waves, unsigned int waveCount) {
	// Hash the exact bytes copied by loadControlROM. A caller's File can have
	// supplied a cached digest when identifying its ROMImage.
	ArrayFile verifiedControl(controlROMData, sizeof(controlROMData));
	if (strcmp(controlROMMap->shortName, "ctrl_mt32_1_07") != 0 ||
			strcmp(verifiedControl.getSHA1(), "b083518fffb7f66b03c23b7eb4f868e62dc5a987") != 0 ||
			waveCount > controlROMMap->pcmCount) {
		return false;
	}
	pcmWaves = new PCMWaveEntry[controlROMMap->pcmCount]();
	if (!initPCMList(controlROMMap->pcmTable, controlROMMap->pcmCount)) {
		return false;
	}
	for (unsigned int i = 0; i < waveCount; ++i) {
		const QndPcmWave &source = waves[i];
		if (source.id >= controlROMMap->pcmCount || source.samples == NULL) {
			return false;
		}
		PCMWaveEntry &wave = pcmWaves[source.id];
		if (source.frames != wave.len || wave.qndGeneratedSamples != NULL) {
			return false;
		}
		for (Bit32u frame = 0; frame < source.frames; ++frame) {
			const float sample = source.samples[frame];
			if (!(sample >= -FLT_MAX && sample <= FLT_MAX)) {
				return false;
			}
		}
		wave.qndGeneratedSamples = source.samples;
	}
	qndGeneratedPcm = true;
	return true;
}

bool Synth::qndCanPlayGeneratedTimbre(const PatchCache cache[4]) const {
	for (unsigned int i = 0; i < 4; ++i) {
		const PatchCache &partial = cache[i];
		if (partial.playPartial && partial.PCMPartial &&
				(partial.pcm >= controlROMMap->pcmCount || pcmWaves[partial.pcm].qndGeneratedSamples == NULL)) {
			return false;
		}
	}
	return true;
}

bool Synth::qndCopyDecodedWave(Bit16u id, float *target, Bit32u frames) const {
	if (!opened || pcmROMData == NULL || target == NULL || frames == 0 || id >= controlROMMap->pcmCount) {
		return false;
	}
	const PCMWaveEntry &wave = pcmWaves[id];
	if (frames != wave.len || wave.addr > pcmROMSize || frames > pcmROMSize - wave.addr) {
		return false;
	}
	const Bit16s *source = pcmROMData + wave.addr;
	for (Bit32u frame = 0; frame < frames; ++frame) {
		target[frame] = LA32FloatWaveGenerator::qndDecodePcmSample(source[frame]);
	}
	return true;
}

bool Synth::qndOpen(const ROMImage &controlROMImage, const ROMImage *pcmROMImage,
		const QndPcmWave *waves, unsigned int waveCount, Bit32u usePartialCount,
		AnalogOutputMode analogOutputMode) {
	if (opened) {""")
    replace("Synth.cpp", """	pcmROMData = new Bit16s[pcmROMSize];

#if MT32EMU_MONITOR_INIT
	printDebug("Loading PCM ROM");
#endif
	if (!loadPCMROM(pcmROMImage)) {
		printDebug("Init Error - Missing PCM ROM image");
		reportHandler->onErrorPCMROM();
		dispose();
		return false;
	}
""", """	if (pcmROMImage == NULL) {
		if (!qndBindGeneratedWaves(waves, waveCount)) {
			dispose();
			return false;
		}
	} else {
		pcmROMData = new Bit16s[pcmROMSize];
#if MT32EMU_MONITOR_INIT
		printDebug("Loading PCM ROM");
#endif
		if (!loadPCMROM(*pcmROMImage)) {
			printDebug("Init Error - Missing PCM ROM image");
			reportHandler->onErrorPCMROM();
			dispose();
			return false;
		}
	}
""")
    replace("Synth.cpp", """	pcmWaves = new PCMWaveEntry[controlROMMap->pcmCount];

#if MT32EMU_MONITOR_INIT
	printDebug("Initialising PCM List");
#endif
	initPCMList(controlROMMap->pcmTable, controlROMMap->pcmCount);
""", """	if (!qndGeneratedPcm) {
		pcmWaves = new PCMWaveEntry[controlROMMap->pcmCount]();
#if MT32EMU_MONITOR_INIT
		printDebug("Initialising PCM List");
#endif
		initPCMList(controlROMMap->pcmTable, controlROMMap->pcmCount);
	}
""")
    replace("Synth.cpp", "\tdelete[] pcmROMData;\n\tpcmROMData = NULL;\n",
            "\tdelete[] pcmROMData;\n\tpcmROMData = NULL;\n\tqndGeneratedPcm = false;\n")

    replace("Part.cpp", "\tsynth->rhythmNotePlayed();\n\tunsigned int key = midiKey;",
            """	if (!synth->qndGeneratedPcm) {
		synth->rhythmNotePlayed();
	}
	unsigned int key = midiKey;""")
    replace("Part.cpp", "\t// CONFIRMED: Two special cases described by Mok\n",
            """	int absTimbreNum = drumTimbreNum + 128;
	TimbreParam *timbre = &synth->mt32ram.timbres[absTimbreNum].timbre;
	if (synth->qndGeneratedPcm) {
		if (drumCache[drumNum][0].dirty) {
			cacheTimbre(drumCache[drumNum], timbre);
		}
		if (!synth->qndCanPlayGeneratedTimbre(drumCache[drumNum])) {
			return;
		}
		synth->rhythmNotePlayed();
	}
	// CONFIRMED: Two special cases described by Mok
""")
    replace("Part.cpp", """	int absTimbreNum = drumTimbreNum + 128;
	TimbreParam *timbre = &synth->mt32ram.timbres[absTimbreNum].timbre;
	memcpy(currentInstr, timbre->common.name, 10);
""", """	memcpy(currentInstr, timbre->common.name, 10);
""")
    replace("Part.cpp", """	playPoly(patchCache, NULL, midiKey, key, velocity);
""", """	if (synth->qndGeneratedPcm && !synth->qndCanPlayGeneratedTimbre(patchCache)) {
		return;
	}
	playPoly(patchCache, NULL, midiKey, key, velocity);
""")
    replace("Partial.cpp", """	if (isPCM()) {
		useLA32Pair->initPCM(pairType, &synth->pcmROMData[pcmWave->addr], pcmWave->len, pcmWave->loop);
""", """	if (isPCM()) {
		if (synth->qndGeneratedPcm) {
			static_cast<LA32FloatPartialPair *>(useLA32Pair)->qndInitPCM(
				pairType, pcmWave->qndGeneratedSamples, pcmWave->len, pcmWave->loop);
		} else {
			useLA32Pair->initPCM(pairType, &synth->pcmROMData[pcmWave->addr], pcmWave->len, pcmWave->loop);
		}
""")

    replace("LA32FloatWaveGenerator.h", "\tconst Bit16s *pcmWaveAddress;\n",
            "\tconst Bit16s *pcmWaveAddress;\n\tconst float *qndGeneratedPcmWave;\n")
    replace("LA32FloatWaveGenerator.h",
            "\tvoid initPCM(const Bit16s * const pcmWaveAddress, const Bit32u pcmWaveLength, const bool pcmWaveLooped, const bool pcmWaveInterpolated);\n",
            """	void initPCM(const Bit16s * const pcmWaveAddress, const Bit32u pcmWaveLength, const bool pcmWaveLooped, const bool pcmWaveInterpolated);
	void qndInitPCM(const float *samples, Bit32u frames, bool looped, bool interpolated);
	static float qndDecodePcmSample(Bit16s pcmSample);
""")
    replace("LA32FloatWaveGenerator.h",
            "\tvoid initPCM(const PairType master, const Bit16s * const pcmWaveAddress, const Bit32u pcmWaveLength, const bool pcmWaveLooped);\n",
            """	void initPCM(const PairType master, const Bit16s * const pcmWaveAddress, const Bit32u pcmWaveLength, const bool pcmWaveLooped);
	void qndInitPCM(PairType master, const float *samples, Bit32u frames, bool looped);
""")
    replace("LA32FloatWaveGenerator.cpp", """	Bit16s pcmSample = pcmWaveAddress[position];
	float sampleValue = EXP2F""", """	if (qndGeneratedPcmWave != NULL) {
		return qndGeneratedPcmWave[position];
	}
	return qndDecodePcmSample(pcmWaveAddress[position]);
}

float LA32FloatWaveGenerator::qndDecodePcmSample(Bit16s pcmSample) {
	float sampleValue = EXP2F""")
    replace("LA32FloatWaveGenerator.cpp", "\tpcmWaveAddress = NULL;\n\tactive = true;\n",
            "\tpcmWaveAddress = NULL;\n\tqndGeneratedPcmWave = NULL;\n\tactive = true;\n")
    replace("LA32FloatWaveGenerator.cpp",
            "\tpcmWaveAddress = usePCMWaveAddress;\n\tpcmWaveLength = usePCMWaveLength;",
            """	pcmWaveAddress = usePCMWaveAddress;
	qndGeneratedPcmWave = NULL;
	pcmWaveLength = usePCMWaveLength;""")
    replace("LA32FloatWaveGenerator.cpp", "// ampVal - Logarithmic amp of the wave generator",
            """void LA32FloatWaveGenerator::qndInitPCM(const float *samples, Bit32u frames, bool looped, bool interpolated) {
	initPCM(NULL, frames, looped, interpolated);
	qndGeneratedPcmWave = samples;
}

// ampVal - Logarithmic amp of the wave generator""")
    replace("LA32FloatWaveGenerator.cpp", "\treturn pcmWaveAddress != NULL;",
            "\treturn pcmWaveAddress != NULL || qndGeneratedPcmWave != NULL;")
    replace("LA32FloatWaveGenerator.cpp", "void LA32FloatPartialPair::generateNextSample(",
            """void LA32FloatPartialPair::qndInitPCM(PairType useMaster, const float *samples, Bit32u frames, bool looped) {
	LA32FloatWaveGenerator &generator = useMaster == MASTER ? master : slave;
	generator.qndInitPCM(samples, frames, looped, useMaster == MASTER || !ringModulated);
}

void LA32FloatPartialPair::generateNextSample(""")

    notice_end = " *  along with this program.  If not, see <http://www.gnu.org/licenses/>.\n */\n"
    for name in ("Synth.h", "Synth.cpp", "Structures.h", "Part.cpp", "Partial.cpp",
                 "LA32FloatWaveGenerator.h", "LA32FloatWaveGenerator.cpp"):
        replace(name, notice_end, notice_end +
                "\n// Modified for QnD on 2026-11-21 to support a generated float PCM source.\n")
