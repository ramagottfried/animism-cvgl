#include "utils/Conversions.hpp"

#include <deque>
#include <iostream>

using namespace std;
using namespace cv;

namespace cvgl
{
    std::vector<float> getRGBA( OSCAtomVector & msg )
    {
        std::vector<float> _rgba;
        for( const auto& a : msg.getAtomVector() )
        {
            _rgba.emplace_back( a->getFloat() );
        }

        for( int i = (int)_rgba.size()-1; i < 3; i++)
        {
            _rgba.emplace_back(1);
        }

        return _rgba;
    }

}
