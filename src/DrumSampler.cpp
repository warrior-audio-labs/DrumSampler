#include "plugin.hpp"
#include "Sample.hpp"
#include "ClipboardPath.hpp"
#include <osdialog.h>
#include <patch.hpp>
#include <thread>
#include <atomic>
#include <fstream>
#include <cstdint>
#include <cstdio>

// Standard module-menu shortcut fallback for keyboard/RackAccess users.
// RackAccess normally handles Command+Enter (Control+Enter on macOS); if its
// key hook is inactive or throws while building a menu, Rack's own key
// dispatch reaches the module widget and opens the same context menu.
static bool warriorIsModuleMenuKey(int key, int mods, int action) {
	if (action != GLFW_PRESS || (key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER))
		return false;
	int m = mods & RACK_MOD_MASK;
	if (m == RACK_MOD_CTRL)
		return true;
#if defined ARCH_MAC
	if (m == GLFW_MOD_CONTROL)
		return true;
#endif
	return false;
}


static std::string dsBasename(const std::string& path) {
	std::size_t slash = path.find_last_of("/\\");
	return (slash == std::string::npos) ? path : path.substr(slash + 1);
}
static bool dsFileExists(const std::string& path) { return !path.empty() && system::isFile(path); }
static uint64_t dsFnv1a64(const std::string& s) {
	uint64_t h = 1469598103934665603ULL;
	for (unsigned char c : s) { h ^= (uint64_t)c; h *= 1099511628211ULL; }
	return h;
}
static std::string dsShortHash(const std::string& s) {
	char buf[16]; std::snprintf(buf, sizeof(buf), "%06x", (unsigned) (dsFnv1a64(s) & 0xFFFFFFULL)); return std::string(buf);
}
static bool dsCopyFile(const std::string& src, const std::string& dst) {
	if (src.empty() || dst.empty() || src == dst) return false;
	std::ifstream in(src, std::ios::binary);
	if (!in) return false;
	std::ofstream out(dst, std::ios::binary | std::ios::trunc);
	if (!out) return false;
	char buf[32768];
	while (in) { in.read(buf, sizeof(buf)); std::streamsize n = in.gcount(); if (n > 0) { out.write(buf, n); if (!out) return false; } }
	out.flush(); return (bool) out;
}
static std::string dsPatchDir() {
	if (!APP || !APP->patch) return std::string();
	std::string patchPath = APP->patch->path;
	if (patchPath.empty()) return std::string();
	return system::getDirectory(patchPath);
}

struct DrumSampler : Module {
	static constexpr int NUM_SLOTS = 8;

	enum ParamId {
		ENUMS(PITCH_PARAM, NUM_SLOTS),
		ENUMS(DECAY_PARAM, NUM_SLOTS),
		ENUMS(VOLUME_PARAM, NUM_SLOTS),
		ENUMS(MUTE_PARAM, NUM_SLOTS),
		ENUMS(REVERSE_PARAM, NUM_SLOTS),
		ENUMS(START_PARAM, NUM_SLOTS),
		ENUMS(END_PARAM, NUM_SLOTS),
		ENUMS(LOOP_PARAM, NUM_SLOTS),
		ENUMS(CHOKE_PARAM, NUM_SLOTS),
		ENUMS(STRETCH_PARAM, NUM_SLOTS),
		ENUMS(HQ_PARAM, NUM_SLOTS),
		PARAMS_LEN
	};
	enum InputId {
		ENUMS(TRIG_INPUT, NUM_SLOTS),
		ENUMS(VOCT_INPUT, NUM_SLOTS),
		ENUMS(DECAY_CV_INPUT, NUM_SLOTS),
		ENUMS(VOLUME_CV_INPUT, NUM_SLOTS),
		ENUMS(START_CV_INPUT, NUM_SLOTS),
		ENUMS(END_CV_INPUT, NUM_SLOTS),
		ENUMS(MUTE_CV_INPUT, NUM_SLOTS),
		ENUMS(REVERSE_CV_INPUT, NUM_SLOTS),
		ENUMS(LOOP_CV_INPUT, NUM_SLOTS),
		ENUMS(STRETCH_CV_INPUT, NUM_SLOTS),
		INPUTS_LEN
	};
	enum OutputId {
		ENUMS(OUT_OUTPUT, NUM_SLOTS),
		MIX_LEFT_OUTPUT,
		MIX_RIGHT_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		LIGHTS_LEN
	};

	struct SlotState {
		std::shared_ptr<SampleBuffer> buffer;
		bool playing = false;
		double phase = 0.0; // frame index in sample
		double grainPhase = 0.0;
		double grainPhase2 = 0.0;
		int grainAge = 0;
		int grainSize = 1024;
		float env = 0.f;
		float vel = 1.f;
		dsp::SchmittTrigger trig;
	};

	SlotState slots[NUM_SLOTS];
	std::string samplePaths[NUM_SLOTS];
	std::string sampleRelativePaths[NUM_SLOTS];
	std::mutex sampleMutex;
	DrumSampler() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		for (int i = 0; i < NUM_SLOTS; i++) {
			configParam(PITCH_PARAM + i, -24.f, 24.f, 0.f, string::f("Slot %d Pitch", i + 1), " st");
			configParam(DECAY_PARAM + i, 0.01f, 2.f, 1.f, string::f("Slot %d Decay", i + 1), " s");
			configParam(VOLUME_PARAM + i, 0.f, 2.f, 1.f, string::f("Slot %d Volume", i + 1), "", 2.f, 60.f);
			configSwitch(MUTE_PARAM + i, 0.f, 1.f, 0.f, string::f("Slot %d Mute", i + 1), {"Off", "On"});
			configSwitch(REVERSE_PARAM + i, 0.f, 1.f, 0.f, string::f("Slot %d Reverse", i + 1), {"Off", "On"});
			configParam(START_PARAM + i, 0.f, 1.f, 0.f, string::f("Slot %d Start", i + 1), "%", 0.f, 100.f);
			configParam(END_PARAM + i, 0.f, 1.f, 1.f, string::f("Slot %d End", i + 1), "%", 0.f, 100.f);
			configSwitch(LOOP_PARAM + i, 0.f, 1.f, 0.f, string::f("Slot %d Loop", i + 1), {"Off", "On"});
			configParam(CHOKE_PARAM + i, 0.f, 8.f, 0.f, string::f("Slot %d Choke Group", i + 1));
			getParamQuantity(CHOKE_PARAM + i)->snapEnabled = true;
			configParam(STRETCH_PARAM + i, 0.25f, 4.f, 1.f, string::f("Slot %d Time Stretch", i + 1), "x");
			configSwitch(HQ_PARAM + i, 0.f, 1.f, 0.f, string::f("Slot %d High Quality", i + 1), {"Off", "On"});
			configInput(TRIG_INPUT + i, string::f("Slot %d Trigger", i + 1));
			configInput(VOCT_INPUT + i, string::f("Slot %d V/Oct", i + 1));
			configInput(DECAY_CV_INPUT + i, string::f("Slot %d Decay CV", i + 1));
			configInput(VOLUME_CV_INPUT + i, string::f("Slot %d Volume CV", i + 1));
			configInput(START_CV_INPUT + i, string::f("Slot %d Start CV", i + 1));
			configInput(END_CV_INPUT + i, string::f("Slot %d End CV", i + 1));
			configInput(MUTE_CV_INPUT + i, string::f("Slot %d Mute CV", i + 1));
			configInput(REVERSE_CV_INPUT + i, string::f("Slot %d Reverse CV", i + 1));
			configInput(LOOP_CV_INPUT + i, string::f("Slot %d Loop CV", i + 1));
			configInput(STRETCH_CV_INPUT + i, string::f("Slot %d Time Stretch CV", i + 1));
			configOutput(OUT_OUTPUT + i, string::f("Slot %d Audio", i + 1));
		}
		configOutput(MIX_LEFT_OUTPUT, "Mix Left");
		configOutput(MIX_RIGHT_OUTPUT, "Mix Right");
	}

	void loadSlot(int slot, const std::string& path) {
		auto buf = SampleBuffer::load(path);
		if (!buf || !buf->loaded()) return; // don't wipe existing sample on failed load
		std::lock_guard<std::mutex> lock(sampleMutex);
		if (slot < 0 || slot >= NUM_SLOTS) return;
		slots[slot].buffer = buf;
		samplePaths[slot] = buf->path.empty() ? path : buf->path;
		sampleRelativePaths[slot].clear(); // refreshed on save when patch path is known
		slots[slot].playing = false;
		slots[slot].phase = 0.0;
		slots[slot].grainPhase = 0.0;
		slots[slot].grainPhase2 = 0.0;
		slots[slot].grainAge = 0;
		slots[slot].env = 0.f;
	}

	void clearSlot(int slot) {
		std::lock_guard<std::mutex> lock(sampleMutex);
		if (slot < 0 || slot >= NUM_SLOTS) return;
		slots[slot].buffer.reset();
		samplePaths[slot].clear();
		sampleRelativePaths[slot].clear();
		slots[slot].playing = false;
		slots[slot].phase = 0.0;
		slots[slot].grainPhase = 0.0;
		slots[slot].grainPhase2 = 0.0;
		slots[slot].grainAge = 0;
		slots[slot].env = 0.f;
	}

	void process(const ProcessArgs& args) override {

		float mixL = 0.f;
		float mixR = 0.f;
		for (int i = 0; i < NUM_SLOTS; i++) {
			std::shared_ptr<SampleBuffer> buffer;
			{
				std::lock_guard<std::mutex> lock(sampleMutex);
				buffer = slots[i].buffer;
			}

			float outL = 0.f;
			float outR = 0.f;
			bool muted = params[MUTE_PARAM + i].getValue() > 0.5f || (inputs[MUTE_CV_INPUT + i].isConnected() && inputs[MUTE_CV_INPUT + i].getVoltage() >= 1.f);
			float volume = clamp(params[VOLUME_PARAM + i].getValue() + (inputs[VOLUME_CV_INPUT + i].isConnected() ? inputs[VOLUME_CV_INPUT + i].getVoltage() * 0.2f : 0.f), 0.f, 2.f);
			float pitchSemis = params[PITCH_PARAM + i].getValue();
			float decaySeconds = clamp(params[DECAY_PARAM + i].getValue() + (inputs[DECAY_CV_INPUT + i].isConnected() ? inputs[DECAY_CV_INPUT + i].getVoltage() * 0.2f : 0.f), 0.01f, 10.f);
			bool reverse = (params[REVERSE_PARAM + i].getValue() > 0.5f) || (inputs[REVERSE_CV_INPUT + i].isConnected() && inputs[REVERSE_CV_INPUT + i].getVoltage() >= 1.f);
			bool loop = (params[LOOP_PARAM + i].getValue() > 0.5f) || (inputs[LOOP_CV_INPUT + i].isConnected() && inputs[LOOP_CV_INPUT + i].getVoltage() >= 1.f);
			float stretch = clamp(params[STRETCH_PARAM + i].getValue() + (inputs[STRETCH_CV_INPUT + i].isConnected() ? inputs[STRETCH_CV_INPUT + i].getVoltage() * 0.2f : 0.f), 0.25f, 4.f);
			int choke = (int)std::round(params[CHOKE_PARAM + i].getValue());
			float startNorm = clamp(params[START_PARAM + i].getValue() + (inputs[START_CV_INPUT + i].isConnected() ? inputs[START_CV_INPUT + i].getVoltage() / 10.f : 0.f), 0.f, 1.f);
			float endNorm = clamp(params[END_PARAM + i].getValue() + (inputs[END_CV_INPUT + i].isConnected() ? inputs[END_CV_INPUT + i].getVoltage() / 10.f : 0.f), 0.f, 1.f);
			if (endNorm < startNorm) std::swap(startNorm, endNorm);
			if (endNorm - startNorm < 0.001f) endNorm = std::min(1.f, startNorm + 0.001f);

			float voct = inputs[VOCT_INPUT + i].isConnected() ? inputs[VOCT_INPUT + i].getVoltage() : 0.f;
			float trigV = inputs[TRIG_INPUT + i].getVoltage();
			if (slots[i].trig.process(rescale(trigV, 0.1f, 2.f, 0.f, 1.f))) {
				if (buffer && buffer->loaded()) {
					// choke: stop other slots in same choke group
					if (choke > 0) {
						for (int j = 0; j < NUM_SLOTS; j++) {
							if (j == i) continue;
							int chokeJ = (int)std::round(params[CHOKE_PARAM + j].getValue());
							if (chokeJ == choke) { slots[j].playing = false; slots[j].env = 0.f; }
						}
					}
					slots[i].playing = true;
					slots[i].env = 1.f;
					// velocity from trigger voltage (1-10V) default 1
					slots[i].vel = clamp(trigV / 10.f, 0.1f, 1.f);
					if (inputs[TRIG_INPUT + i].getVoltage() <= 0.f) slots[i].vel = 1.f;
					// Start position
					size_t startFrame = (size_t)std::floor(startNorm * (float)(buffer->frames() - 1));
					size_t endFrame = (size_t)std::floor(endNorm * (float)(buffer->frames() - 1));
					if (endFrame <= startFrame) endFrame = std::min(buffer->frames() - 1, startFrame + 1);
					slots[i].phase = reverse ? (double)endFrame : (double)startFrame;
					slots[i].grainPhase = 0.0;
					slots[i].grainPhase2 = 0.0;
					slots[i].grainAge = 0;
					slots[i].grainSize = (int)clamp((int)std::round(APP->engine->getSampleRate() * 0.04), 256, 4096);
				}
			}

			if (slots[i].playing && buffer && buffer->loaded() && !muted) {
				size_t startFrame = (size_t)std::floor(startNorm * (float)(buffer->frames() - 1));
				size_t endFrame = (size_t)std::floor(endNorm * (float)(buffer->frames() - 1));
				if (endFrame <= startFrame) endFrame = std::min(buffer->frames() - 1, startFrame + 1);

				double pitchRate = std::pow(2.0, (double)(pitchSemis + voct * 12.f) / 12.0);
				double srRatio = (double)buffer->sampleRate / std::max(1.0, (double)args.sampleRate);
				bool useGranular = std::fabs(stretch - 1.0f) > 0.01f;
				bool hq = params[HQ_PARAM + i].getValue() > 0.5f;
				float sl = 0.f, sr = 0.f;
				if (!useGranular) {
					double p = slots[i].phase;
					sl = hq ? buffer->sampleLHQ(p) : buffer->sampleL(p);
					sr = hq ? buffer->sampleRHQ(p) : buffer->sampleR(p);
				} else {
					if (slots[i].grainSize < 256) slots[i].grainSize = (int)clamp((int)std::round(args.sampleRate * 0.04), 256, 4096);
					int gSize = slots[i].grainSize;
					auto grainWindow = [&](int age) -> float {
						float x = (float)age / (float)std::max(1, gSize);
						return 0.5f - 0.5f * std::cos(2.f * float(M_PI) * x);
					};
					double gp = slots[i].phase + slots[i].grainPhase;
					if (gp < (double)startFrame) gp = (double)startFrame;
					if (gp > (double)endFrame) gp = (double)endFrame;
					float w1 = grainWindow(slots[i].grainAge);
					sl += (hq ? buffer->sampleLHQ(gp) : buffer->sampleL(gp)) * w1;
					sr += (hq ? buffer->sampleRHQ(gp) : buffer->sampleR(gp)) * w1;
					int age2 = slots[i].grainAge + gSize / 2;
					if (age2 >= gSize) age2 -= gSize;
					double gp2 = slots[i].phase + slots[i].grainPhase2;
					if (gp2 < (double)startFrame) gp2 = (double)startFrame;
					if (gp2 > (double)endFrame) gp2 = (double)endFrame;
					float w2 = grainWindow(age2);
					sl += (hq ? buffer->sampleLHQ(gp2) : buffer->sampleL(gp2)) * w2;
					sr += (hq ? buffer->sampleRHQ(gp2) : buffer->sampleR(gp2)) * w2;
					float wsum = w1 + w2;
					if (wsum > 0.0001f) { sl /= wsum; sr /= wsum; }
					double pitchStep = pitchRate * srRatio;
					slots[i].grainPhase += reverse ? -pitchStep : pitchStep;
					slots[i].grainPhase2 += reverse ? -pitchStep : pitchStep;
					slots[i].grainAge++;
					if (slots[i].grainAge >= gSize) {
						slots[i].grainAge = 0;
						slots[i].grainPhase = 0.0;
						double timeStep = (double)gSize * stretch * srRatio;
						if (reverse) slots[i].phase -= timeStep; else slots[i].phase += timeStep;
					}
					if (age2 == 0) slots[i].grainPhase2 = 0.0;
				}
				float g = slots[i].env * slots[i].vel * volume;
				outL = sl * g;
				outR = sr * g;

				if (!useGranular) {
					// Advance phase (stretch scales playback rate)
					double speed = pitchRate * stretch * srRatio;
					if (reverse) {
						slots[i].phase -= speed;
						if (slots[i].phase <= (double)startFrame) {
							if (loop) slots[i].phase = (double)endFrame;
							else { slots[i].playing = false; slots[i].phase = (double)startFrame; }
						}
					} else {
						slots[i].phase += speed;
						if (slots[i].phase >= (double)endFrame) {
							if (loop) slots[i].phase = (double)startFrame;
							else { slots[i].playing = false; slots[i].phase = (double)endFrame; }
						}
					}
				} else {
					if (reverse) {
						if (slots[i].phase <= (double)startFrame) {
							if (loop) slots[i].phase = (double)endFrame;
							else { slots[i].playing = false; slots[i].phase = (double)startFrame; }
						}
					} else {
						if (slots[i].phase >= (double)endFrame) {
							if (loop) slots[i].phase = (double)startFrame;
							else { slots[i].playing = false; slots[i].phase = (double)endFrame; }
						}
					}
				}

				// Decay envelope (simple exponential)
				float decayCoeff = std::exp(-1.f / std::max(0.001f, decaySeconds * args.sampleRate));
				slots[i].env *= decayCoeff;
				if (slots[i].env < 0.0005f) {
					slots[i].playing = false;
					slots[i].env = 0.f;
				}
			} else {
				// keep env/phase stable when muted/not playing
				if (!slots[i].playing) slots[i].env = 0.f;
			}

			float outMono = (outL + outR) * 0.5f;
			outputs[OUT_OUTPUT + i].setVoltage(clamp(outMono * 5.f, -10.f, 10.f));
			mixL += outL;
			mixR += outR;
		}
		float outMixL = mixL;
		float outMixR = mixR;
		bool leftConnected = outputs[MIX_LEFT_OUTPUT].isConnected();
		bool rightConnected = outputs[MIX_RIGHT_OUTPUT].isConnected();
		if (leftConnected && !rightConnected) {
			outMixL = (mixL + mixR) * 0.5f;
			outMixR = 0.f;
		} else if (!leftConnected && rightConnected) {
			outMixR = (mixL + mixR) * 0.5f;
			outMixL = 0.f;
		}
		outputs[MIX_LEFT_OUTPUT].setVoltage(clamp(outMixL * 5.f, -10.f, 10.f));
		outputs[MIX_RIGHT_OUTPUT].setVoltage(clamp(outMixR * 5.f, -10.f, 10.f));
	}

	void ensurePortableSamplePathsForSave() {
		const std::string patchDir = dsPatchDir();
		if (patchDir.empty()) return;
		const std::string samplesDir = system::join(patchDir, "Samples");
		system::createDirectories(samplesDir);
		for (int i = 0; i < NUM_SLOTS; i++) {
			std::shared_ptr<SampleBuffer> buffer;
			std::string absPath;
			std::string relPath;
			{
				std::lock_guard<std::mutex> lock(sampleMutex);
				buffer = slots[i].buffer;
				absPath = samplePaths[i];
				relPath = sampleRelativePaths[i];
			}
			std::string source = absPath;
			if (buffer && buffer->loaded() && !buffer->path.empty()) source = buffer->path;
			if (source.empty() && !relPath.empty()) {
				std::string resolved = system::join(patchDir, relPath);
				if (dsFileExists(resolved)) source = resolved;
			}
			if (source.empty()) continue;
			std::string samplesPrefix = samplesDir + "/";
			if (source.rfind(samplesPrefix, 0) == 0) {
				std::lock_guard<std::mutex> lock(sampleMutex);
				sampleRelativePaths[i] = std::string("Samples/") + source.substr(samplesPrefix.size());
				if (samplePaths[i].empty()) samplePaths[i] = source;
				continue;
			}
			if (!dsFileExists(source)) {
				std::lock_guard<std::mutex> lock(sampleMutex);
				if (samplePaths[i].empty()) samplePaths[i] = source;
				continue;
			}
			std::string base = dsBasename(source);
			if (base.empty()) base = string::f("slot_%02d.wav", i + 1);
			std::string destBase = base;
			std::string dest = system::join(samplesDir, destBase);
			if (dsFileExists(dest) && dest != source) {
				std::size_t dot = base.find_last_of('.');
				std::string stem = (dot == std::string::npos) ? base : base.substr(0, dot);
				std::string ext = (dot == std::string::npos) ? std::string() : base.substr(dot);
				destBase = stem + "__" + dsShortHash(source) + ext;
				dest = system::join(samplesDir, destBase);
				if (dsFileExists(dest) && dest != source) {
					destBase = stem + "__" + dsShortHash(source) + string::f("_s%02d", i + 1) + ext;
					dest = system::join(samplesDir, destBase);
				}
			}
			bool ok = dsFileExists(dest) || dsCopyFile(source, dest);
			std::lock_guard<std::mutex> lock(sampleMutex);
			if (ok) {
				sampleRelativePaths[i] = std::string("Samples/") + destBase;
				if (samplePaths[i].empty()) samplePaths[i] = source;
			} else {
				if (samplePaths[i].empty()) samplePaths[i] = source;
			}
		}
	}

	json_t* dataToJson() override {
		ensurePortableSamplePathsForSave();
		json_t* rootJ = json_object();
		json_t* slotsJ = json_array();
		for (int i = 0; i < NUM_SLOTS; i++) {
			json_t* sJ = json_object();
			std::shared_ptr<SampleBuffer> buffer;
			std::string absPath;
			std::string relPath;
			{
				std::lock_guard<std::mutex> lock(sampleMutex);
				buffer = slots[i].buffer;
				absPath = samplePaths[i];
				relPath = sampleRelativePaths[i];
			}
			const std::string& pathToSave = !absPath.empty() ? absPath : (buffer ? buffer->path : std::string());
			json_object_set_new(sJ, "path", pathToSave.empty() ? json_null() : json_string(pathToSave.c_str()));
			json_object_set_new(sJ, "relativePath", relPath.empty() ? json_string("") : json_string(relPath.c_str()));
			json_array_append_new(slotsJ, sJ);
		}
		json_object_set_new(rootJ, "slots", slotsJ);
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		if (!rootJ) return;
		json_t* slotsJ = json_object_get(rootJ, "slots");
		if (!slotsJ || !json_is_array(slotsJ)) return;
		size_t n = std::min((size_t)NUM_SLOTS, json_array_size(slotsJ));
		const std::string patchDir = dsPatchDir();
		for (size_t i = 0; i < n; i++) {
			json_t* sJ = json_array_get(slotsJ, i);
			if (!sJ) continue;
			std::string absPath;
			std::string relPath;
			json_t* pathJ = json_object_get(sJ, "path");
			if (pathJ && json_is_string(pathJ)) {
				const char* pth = json_string_value(pathJ);
				if (pth && *pth) absPath = pth;
			}
			json_t* relJ = json_object_get(sJ, "relativePath");
			if (relJ && json_is_string(relJ)) {
				const char* rp = json_string_value(relJ);
				if (rp && *rp) relPath = rp;
			}
			{
				std::lock_guard<std::mutex> lock(sampleMutex);
				samplePaths[i] = absPath;
				sampleRelativePaths[i] = relPath;
			}
			std::vector<std::string> candidates;
			if (!relPath.empty() && !patchDir.empty()) candidates.push_back(system::join(patchDir, relPath));
			if (!absPath.empty()) candidates.push_back(absPath);
			for (size_t ci = 0; ci < candidates.size(); ci++) {
				const std::string& cand = candidates[ci];
				if (cand.empty()) continue;
				bool dup = false;
				for (size_t cj = 0; cj < ci; cj++) { if (candidates[cj] == cand) { dup = true; break; } }
				if (dup) continue;
				auto buf = SampleBuffer::load(cand);
				if (buf && buf->loaded()) {
					std::lock_guard<std::mutex> lock(sampleMutex);
					slots[i].buffer = buf;
					slots[i].playing = false;
					slots[i].phase = 0.0;
					slots[i].env = 0.f;
					samplePaths[i] = absPath.empty() ? buf->path : absPath;
					sampleRelativePaths[i] = relPath;
					break;
				}
			}
		}
	}
};

struct DrumSamplerWidget : ModuleWidget {
	DrumSamplerWidget(DrumSampler* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/DrumSampler.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// 8 slots in rows. Grouped per slot for Rack Access tab order:
		// performance inputs -> main params -> output -> modulation CV inputs.
		for (int i = 0; i < DrumSampler::NUM_SLOTS; i++) {
			float y = 18.f + i * 12.5f;
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(5.f, y)), module, DrumSampler::TRIG_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(12.f, y)), module, DrumSampler::VOCT_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(19.f, y)), module, DrumSampler::START_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(26.f, y)), module, DrumSampler::END_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(33.f, y)), module, DrumSampler::DECAY_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(40.f, y)), module, DrumSampler::VOLUME_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(47.f, y)), module, DrumSampler::MUTE_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(54.f, y)), module, DrumSampler::REVERSE_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(61.f, y)), module, DrumSampler::LOOP_CV_INPUT + i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(68.f, y)), module, DrumSampler::STRETCH_CV_INPUT + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(78.f, y)), module, DrumSampler::PITCH_PARAM + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(86.f, y)), module, DrumSampler::START_PARAM + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(94.f, y)), module, DrumSampler::END_PARAM + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(102.f, y)), module, DrumSampler::DECAY_PARAM + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(110.f, y)), module, DrumSampler::VOLUME_PARAM + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(118.f, y)), module, DrumSampler::STRETCH_PARAM + i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(126.f, y)), module, DrumSampler::CHOKE_PARAM + i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(134.f, y)), module, DrumSampler::LOOP_PARAM + i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(140.f, y)), module, DrumSampler::MUTE_PARAM + i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(146.f, y)), module, DrumSampler::REVERSE_PARAM + i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(152.f, y)), module, DrumSampler::HQ_PARAM + i));
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(160.f, y)), module, DrumSampler::OUT_OUTPUT + i));
		}
		// Mix output
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(152.f, 118.f)), module, DrumSampler::MIX_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(160.f, 118.f)), module, DrumSampler::MIX_RIGHT_OUTPUT));
	}

		void onSelectKey(const SelectKeyEvent& e) override {
		if (warriorIsModuleMenuKey(e.key, e.mods, e.action)) {
			createContextMenu();
			e.consume(this);
			return;
		}
		ModuleWidget::onSelectKey(e);
	}
	void onHoverKey(const HoverKeyEvent& e) override {
		if (warriorIsModuleMenuKey(e.key, e.mods, e.action)) {
			createContextMenu();
			e.consume(this);
			return;
		}
		ModuleWidget::onHoverKey(e);
	}

void appendContextMenu(Menu* menu) override {
	try {
		DrumSampler* module = dynamic_cast<DrumSampler*>(this->module);
		if (!module) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Samples (per slot)"));
		for (int i = 0; i < DrumSampler::NUM_SLOTS; i++) {
			int slot = i;
			std::string name = "Empty";
			{
				std::lock_guard<std::mutex> lock(module->sampleMutex);
				if (module->slots[i].buffer && module->slots[i].buffer->loaded()) name = module->slots[i].buffer->name;
			}
			menu->addChild(createMenuLabel(string::f("Slot %02d: %s", i + 1, name.c_str())));
			menu->addChild(createMenuItem(string::f("Slot %02d: Load sample...", i + 1), "", [=]() {
				osdialog_filters* filters = osdialog_filters_parse("WAV:wav;AIFF:aif,aiff;FLAC:flac;MP3:mp3;OGG:ogg");
				char* pathC = osdialog_file(OSDIALOG_OPEN, NULL, NULL, filters);
				osdialog_filters_free(filters);
				if (!pathC) return;
				std::string path = pathC;
				std::free(pathC);
				module->loadSlot(slot, path);
			}));
			menu->addChild(createMenuItem(string::f("Slot %02d: Paste file path from clipboard", i + 1), "", [=]() {
				std::string path = getClipboardFilePath();
				if (!path.empty()) {
					module->loadSlot(slot, path);
				}
			}));
			menu->addChild(createMenuItem(string::f("Slot %02d: Clear sample", i + 1), "", [=]() {
				module->clearSlot(slot);
			}));
		}
		menu->addChild(new MenuSeparator);
		for (int i = 0; i < DrumSampler::NUM_SLOTS; i++) {
			int slot = i;
			menu->addChild(createMenuItem(string::f("Slot %02d: Clear sample", i + 1), "", [=]() {
				module->clearSlot(slot);
			}));
		}
		} catch (...) {
		// Never throw into Rack menu building (RackAccess catches exceptions).
	}
}
};

Model* modelDrumSampler = createModel<DrumSampler, DrumSamplerWidget>("DrumSampler");
