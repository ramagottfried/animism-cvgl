#include "utils/HelperFunctions.hpp"
#include <iostream>
#include <cctype>
#include <optional>

using namespace std;

namespace {

// "<letter><accidental?>" -> semitone within the octave (Cb is -1, B# is 12 --
// the octave arithmetic absorbs both), or nullopt when the name
// is not a note name at all. The semitone is COMPUTED from the letter plus the
// accidental rather than looked up in a list of spellings: a hand-kept list
// cannot be complete (the one this replaced had 17 entries and no b#, e#, cb,
// fb or double accidental, and fell through to 0 -- which is C-1, a real note --
// for anything it didn't know). The first character is the letter and everything
// after it is the accidental, so "bb" is B-flat and "bbb" is B-double-flat.
// Case-insensitive throughout ("EB:5" == "eb:5" == "Eb:5").
optional<int32_t> noteNameToStep( const string & noteName )
{
    if( noteName.empty() ) return nullopt;

    int32_t step;
    switch( tolower( (unsigned char)noteName[0] ) )
    {
        case 'c': step = 0;  break;
        case 'd': step = 2;  break;
        case 'e': step = 4;  break;
        case 'f': step = 5;  break;
        case 'g': step = 7;  break;
        case 'a': step = 9;  break;
        case 'b': step = 11; break;
        default:  return nullopt;
    }

    string acc = noteName.substr(1);
    for( auto & ch : acc ) ch = tolower( (unsigned char)ch );

    int32_t offset;
    if(      acc == ""   || acc == "n"  ) offset =  0;
    else if( acc == "#"                 ) offset =  1;
    else if( acc == "##" || acc == "x"  ) offset =  2;
    else if( acc == "b"                 ) offset = -1;
    else if( acc == "bb"                ) offset = -2;
    else return nullopt;

    return step + offset;
}

} // namespace

// Note name -> fractional MIDI number: "<Name>:<octave>[+-]<cents>", e.g.
// "F#:4-21" -> 65.79, "Bb:3+15" -> 58.15, "C:4" -> 60, "C:-1" -> 0.
// Mirrors svg-parse-to-data's pitch_to_midi.js port (kept in sync by hand);
// that repo precomputes `midi` from this same arithmetic, so a consumer
// re-deriving from a `pitch` string through the Lua ntom() global must agree.
//
// A name it cannot read returns 0 -- as before, so no caller's arithmetic
// changes shape -- but says so on stderr: 0 is MIDI note C-1, not an error
// code, and the silent fallback is how a B# read off a drawing became C-1 with
// nothing in the log.
double cvgl::ntom( const string & note )
{
    int32_t oct = 0;
    double cent_offset = 0;
    string note_name(note);

    const size_t found = note.find(":");
    if( found != std::string::npos )
    {
        note_name = note.substr(0, found);
        const string offset_str = note.substr(found+1);

        // The octave's own sign is part of the octave: the cents sign is the
        // first +/- AFTER the octave digits, not the first one in the string
        // (searching for the first '-' read "-1" as an empty octave plus -1
        // cents, and stoi("") threw).
        size_t pos = 0;
        if( pos < offset_str.size() && (offset_str[pos] == '-' || offset_str[pos] == '+') ) ++pos;
        const size_t digits_start = pos;
        while( pos < offset_str.size() && isdigit( (unsigned char)offset_str[pos] ) ) ++pos;

        if( pos == digits_start )
        {
            cerr << "[ntom] Unparseable octave in \"" << note << "\" -- returning 0 (which is MIDI note C-1)." << endl;
            return 0;
        }

        oct = stoi( offset_str.substr(0, pos) );

        if( pos < offset_str.size() )
        {
            if( offset_str[pos] != '-' && offset_str[pos] != '+' )
            {
                cerr << "[ntom] Unparseable cents in \"" << note << "\" -- returning 0 (which is MIDI note C-1)." << endl;
                return 0;
            }
            try {
                size_t consumed = 0;
                cent_offset = stod( offset_str.substr(pos), &consumed );
                if( pos + consumed != offset_str.size() ) throw invalid_argument("trailing");
            } catch( const exception & ) {
                cerr << "[ntom] Unparseable cents in \"" << note << "\" -- returning 0 (which is MIDI note C-1)." << endl;
                return 0;
            }
        }
    }

    const optional<int32_t> step = noteNameToStep( note_name );
    if( !step )
    {
        cerr << "[ntom] Unrecognized note name \"" << note_name << "\" in \"" << note << "\" -- returning 0 (which is MIDI note C-1)." << endl;
        return 0;
    }

    return *step + (12*(oct+1)) + (cent_offset * 0.01);
}


double cvgl::lineLookup( double t, std::vector<double> x, std::vector<double> y )
{
    if( t <= x[0] )
        return y[0];
    else if( t == x.back() )
         return y.back();
    
    size_t len = x.size();
    for( int i = 1; i < len; ++i )
    {
        int prevIdx = i - 1;
        if( t >= x[prevIdx] && t < x[i] )
        {
            double x_range = x[i] - x[prevIdx];
            double y_range = y[i] - y[prevIdx];
            double rel_t = (t - x[prevIdx]) / x_range;
            return y[prevIdx] + (rel_t * y_range);
        }
    }
    
    
//    if( i >= len-1 )
    
    return y.back();
   
}

Eigen::ArrayXd cvgl::lineLookup( const Eigen::ArrayXd& t, const std::vector<double>& x, const std::vector<double>& y )
{
    Eigen::ArrayXd amps = t.unaryExpr([&]( double _t ){
        return lineLookup(_t, x, y);
    });
    return std::move(amps);
}


