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
