package emitter

import "testing"

func TestFiberBindings(t *testing.T) {
	bindings := map[string]string{
		"hVYD7Ou2pCQ": "sceFiberInitialize",
		"7+OJIpko9RY": "sceFiberInitializeWithInternalOptionImpl",
		"asjUJJ+aa8s": "sceFiberOptParamInitialize",
		"JeNX5F-NzQU": "sceFiberFinalize",
		"a0LLrZWac0M": "sceFiberRun",
		"PFT2S-tJ7Uk": "sceFiberSwitch",
		"p+zLIOg27zU": "sceFiberGetSelf",
		"B0ZX2hx9DMw": "sceFiberReturnToThread",
		"avfGJ94g36Q": "sceFiberAttachContextAndRun",
		"ZqhZFuzKT6U": "sceFiberAttachContextAndSwitch",
		"uq2Y5BFz0PE": "sceFiberGetInfo",
		"Lcqty+QNWFc": "sceFiberStartContextSizeCheck",
		"Kj4nXMpnM8Y": "sceFiberStopContextSizeCheck",
		"JzyT91ucGDc": "sceFiberRename",
		"0dy4JtMUcMQ": "sceFiberGetThreadFramePointerAddress",
	}
	for nid, symbol := range bindings {
		for _, name := range []string{nid, nid + "#fiber#fiber", symbol, "_" + symbol} {
			shim, ok := LookupShim(name)
			if !ok || shim != "shim_"+symbol {
				t.Errorf("%s: got %s/%v", name, shim, ok)
			}
		}
	}
	if shim, ok := LookupShim("_sceFiberInitializeImpl"); !ok || shim != "shim_sceFiberInitialize" {
		t.Fatalf("InitializeImpl ABI alias: %s/%v", shim, ok)
	}
}
