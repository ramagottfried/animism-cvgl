/*
============================================================================
Sequence Library (SeqLib)
Separated Logic for Includes
============================================================================
*/

(
~seqLib = (
    // -------------------------------------------------------------
    // 1. DRIVER
    // -------------------------------------------------------------
    makeDriver: { |self, durBuf, len, loop=0|
        var durIndex, durPattern, timer, trig, count, runGate;
        
        // Duration Loop: Always cycles for the rhythm
        durIndex = Dseries(0, 1, inf) % len;
        durPattern = Dbufrd(durBuf, durIndex);
        
        timer = TDuty.ar(durPattern, reset: 0, level: 1, doneAction: 0, gapFirst: 1);
        trig = timer + Impulse.ar(0);
        
        // Gate Logic: Closes if loop=0 and count exceeds len
        count = PulseCount.ar(trig);
        runGate = (loop + (count <= len)) > 0;
        
        // Return Event
        (trig: trig, gate: runGate, len: len, loop: loop)
    },
    
    // -------------------------------------------------------------
    // 2. PARAM
    // -------------------------------------------------------------
    makeParam: { |self, driver, valBuf, interpBuf, scale=1, offset=0, loop=1|

        var trig = driver.trig;
        var len = driver.len; 
        
        // Mix outcomes based on loop state (assumes loop is 0 or 1)
        // Note: We use simple math mixing which works for Demand + Control rate interaction
        var index = Dseries(0, 1, inf) % len;
        
        var rawVal = Demand.ar(trig, 0, Dbufrd(valBuf, index));
        var interpTime = Demand.ar(trig, 0, Dbufrd(interpBuf, index));

        var sig = VarLag.ar(rawVal, interpTime, warp: \lin);

        // Scale & Offset
        sig = (sig * scale) + offset;
        sig
    },
    
    // -------------------------------------------------------------
    // 3. PHASOR DRIVER (Time-based)
    // -------------------------------------------------------------
    makePhasorDriver: { |self, dur=1, loop=0, trigger=1|
        var rate, phase, gate, doneTrig;
        
        // Rate: 1 / dur (Scan through 0..1 in 'dur' seconds)
        // Protect against divide by zero
        rate = (1 / dur.max(0.0001));
        
        // Loop Logic:
        // Use Phaser for looping (resets to 0)
        // Use Sweep for one-shot (continues past 1, we clamp or gate it)
        
        // We can actually use Sweep for both if we reset it manually, 
        // but Phasor is more standard for looping. 
        // Let's use a unified approach if possible to save UGens, 
        // OR explicit branching for clarity.
        
        phase = Select.ar(loop, [
            Sweep.ar(trigger, rate),           // 0: One Shot (Goes 0 -> inf)
            Phasor.ar(trigger, rate * SampleDur.ir, 0, 1, 0) // 1: Loop (0 -> 1)
        ]);
        
        // Gate: High while phase < 1 (for One Shot) OR Always High (for Loop)
        gate = (phase <= 1) + loop > 0;
        
        // Optional: Logic to snap phase to 1.0 if over? 
        // For IndexInBetween, values > size are clamped or handled.
        // But for safety in one-shot:
        phase = phase.clip(0, 1);
        
        (phase: phase, gate: gate, dur: dur, loop: loop)
    },

    // -------------------------------------------------------------
    // 4. BREAKPOINT PARAM (Time/Val pair)
    // -------------------------------------------------------------
    makeXYParam: { |self, driver, xBuf, yBuf, slideBuf, scale=1, offset=0|
        var index, sig, stepped, linear, slideMix;
        
        // 1. Find where 'phase' falls within the Time Buffer values
        // IndexInBetween returns integer part (index) and fractional part
        index = IndexInBetween.ar(xBuf, driver.phase);
        
        // 2. Interpolate the Value Buffer
        // We calculate both stepped and linear and blend them
        stepped = Index.ar(yBuf, index);
        linear = IndexL.ar(yBuf, index);
        
        // 3. Curve Lookup
        // Look up the curve type for the *current segment* (using the integer index)
        slideMix = Index.ar(slideBuf, index);
        
        sig = (linear * slideMix) + (stepped * (1 - slideMix));
        
        // 4. Scale
        sig = (sig * scale) + offset;
        sig
    },

    makePhasorParams: { |self, driver ... specs|
        specs.collect { |spec|
            self.makeXYParam(driver, *spec)
        }
    },

    makePhasorDriverAndParams: { |self, dur, loop=0, t_trig=1 ... specs|
        var driver = self.makePhasorDriver(dur, loop, t_trig);
        var params = specs.collect { |spec|
            self.makeXYParam(driver, *spec)
        };
        // Return [driverGate, param1, param2...]
        // driverGate handles the note lifecycle (doneAction: 2)
        var driverGate = EnvGen.ar(Env.asr(0.001, 1, 0.01), gate: driver.gate, doneAction: 2);
        
        [driverGate] ++ params
    },

    // -------------------------------------------------------------
    // 5. OUTPUT ROUTING
    // -------------------------------------------------------------
    makeOutput: { |self, sig, out, send1Bus, send1Amt=0, send2Bus, send2Amt=0|
        // 1. Main Output
        Out.ar(out, sig);
        
        // 2. Send 1
        Out.ar(send1Bus, sig * send1Amt);
        
        // 3. Send 2
        Out.ar(send2Bus, sig * send2Amt);
    },

    /**
     * Buffer-Based Routing
     * @param routeBuf: Buffer containing [bus0, amp0, bus1, amp1, ...]
     * @param numSends: Number of sends to iterate (fixed at compile time).
     */
    makeOutputBuff: { |self, sig, routeBuf, numSends=4|
        numSends.do { |i|
            var baseIdx = i * 2;
            var bus = Index.kr(routeBuf, baseIdx);
            var amp = Index.kr(routeBuf, baseIdx + 1);
            
            // Optimization: We could use Select/Gate to avoid sending to 0 if amp is 0,
            // but Out.ar adds to the bus, and adding 0 is cheap.
            Out.ar(bus, sig * amp);
        };
    },
    /**
     * Buffer-Based Routing (Separated Map)
     * @param sig: Audio signal
     * @param ampBuf: Buffer containing [amp0, amp1, ...]
     * @param busBuf: Buffer containing [bus0, bus1, ...] (The "Map")
     * @param numSends: Number of sends to iterate (fixed at compile time).
     */
    makeOutputMapped: { |self, sig, ampBuf, busBuf, numSends=4|
        numSends.do { |i|
            var bus = Index.kr(busBuf, i);
            var amp = Index.kr(ampBuf, i);
            Out.ar(bus, sig * amp);
        };
    },


    // -------------------------------------------------------------
    // 5. SYNTHDEF LOADER HELPER
    // -------------------------------------------------------------
    // You can add standard synthdefs here, or just use this file for the functions.
    init: { |self| 
        "SeqLib Initialized.".postln; 
        self
    }
);

~seqLib.init; // Return self on load
)
