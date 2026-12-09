(

~presets = (

    1: (
        playSpeed: [0,1,1],
        foo: [0,1,1]    
    
    ),
    2: (
        playSpeed: [11,0,1],
        foo: [11,0,1]
    )
);



~presets[2].keys.do({|key|
    postln("Key: " ++ key);
    postln("Value: " ++ ~presets[2][key]);
});



// the linear interpolation function, a is start, b is end, phase is 0-1
~linearInterp = {|a, b, phase|
    a + ((b - a) * phase);
};

~interpPresets = {|preset1, preset2, phase|
    // the preset to return with the interpolated values
    var interpPreset = ();
    // get the keys from the first preset
    var keys = preset1.keys;
    // interate over the keys and interpolate the values from both presets
    // note this assumes that both presets have the same keys and that the values are numbers or arrays of numbers
    keys.do { |k|
        interpPreset[k] = ~linearInterp.(preset1[k], preset2[k], phase);
    };
    // return the interpolated preset
    interpPreset
};

)

// call it to interpolate between the two presets, here with a phase of 0.5 (halfway)
~interpPresets.(~presets[1], ~presets[2], 0.5)


