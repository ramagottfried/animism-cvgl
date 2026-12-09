
#include "camera/DeckLinkCamera.hpp"
#include <inttypes.h>
#include <iostream>
#include <thread>

using namespace std;

DeckLinkCamera::DeckLinkCamera(int index) : m_refCount(1)
{
    if( index && blackmagicScan( index ) == 0 )
    {
        blackmagic = true;

        m_type = "blackmagic";

        m_thread_pool = std::make_unique<ThreadPool>(2);

        // lock and wait for auto-detection to update
        printf("checking for lock \n");
        
        m_mutex.try_lock_for(std::chrono::seconds(2));
        printf("exiting mutex lock with size : %d %d\n" , m_width, m_height);

        m_mutex.unlock();
        init_softlock = false;
        pause(true);
        
    }
    else
    {
    }
}

void DeckLinkCamera::start()
{
    if( blackmagic && m_deckLinkInput ){
        m_deckLinkInput->StartStreams();
        m_isplaying = true;
    }
}

void DeckLinkCamera::pause(bool should_pause)
{
    if( blackmagic && m_deckLinkInput )
    {
        m_deckLinkInput->StopStreams();
        m_isplaying = false;

    }
}

void DeckLinkCamera::stop()
{
    if( !blackmagic )
        return;
    
    // Mark as stopped FIRST to prevent new callbacks from processing
    blackmagic = false;
    
    if( m_deckLinkInput )
    {
        // 1. Stop the streams
        m_deckLinkInput->StopStreams();
        m_isplaying = false;
        
        // 2. Flush any pending frames to complete in-flight callbacks
        m_deckLinkInput->FlushStreams();
        
        // 3. Set callback to NULL to prevent further callbacks
        m_deckLinkInput->SetCallback(nullptr);
        
        // 4. Wait a short time for async dispatch queue to settle
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        
        // 5. Disable the video input interface
        m_deckLinkInput->DisableVideoInput();
    }
    
    // 6. Release resources in reverse order of acquisition
    if(m_deckLinkAttributes != NULL) {
        m_deckLinkAttributes->Release();
        m_deckLinkAttributes = NULL;
    }
    
    if(m_deckLinkInput != NULL) {
        m_deckLinkInput->Release();
        m_deckLinkInput = NULL;
    }
    
    if(m_deckLink != NULL) {
        m_deckLink->Release();
        m_deckLink = NULL;
    }
}


int DeckLinkCamera::blackmagicScan( int index )
{
    
    IDeckLinkIterator * deckLinkIterator = NULL;
    HRESULT             result;
    bool                supported;
    int32_t       returnCode = 1;
    
    Initialize();
    
    if (GetDeckLinkIterator(&deckLinkIterator) != S_OK)
    {
        fprintf(stderr, "A DeckLink iterator could not be created.  The DeckLink drivers may not be installed.\n");
        
        if( deckLinkIterator )
            deckLinkIterator->Release();
        
        stop();
        return returnCode;
    }
    
    // iterate decklink ports to get to index number
    while( index-- )
    {
        result = deckLinkIterator->Next(&m_deckLink);
        if (result != S_OK)
        {
            fprintf(stderr, "Could not find DeckLink device - result = %08x\n", result);

            if( deckLinkIterator )
                deckLinkIterator->Release();
            
            stop();
            return returnCode;
            
        }
    }
    
#if defined(__APPLE__)
    CFStringRef name;
#elif defined(__linux__)
    const char* name;
#endif
    
    m_deckLink->GetDisplayName(&name);
    cout << "device check : " << name << endl;
    STRINGFREE(name);
    
    
    result = m_deckLink->QueryInterface(IID_IDeckLinkProfileAttributes, (void**)&m_deckLinkAttributes);
    if (result != S_OK)
    {
        fprintf(stderr, "Could not obtain the IDeckLinkAttributes interface - result = %08x\n", result);
        goto bail;
    }
    
    // Determine whether the DeckLink device supports input format detection
    result = m_deckLinkAttributes->GetFlag(BMDDeckLinkSupportsInputFormatDetection, &supported);
    if ((result != S_OK) || (supported == false))
    {
        fprintf(stderr, "Device does not support automatic mode detection\n");
        goto bail;
    }
    
    result = m_deckLink->QueryInterface(IID_IDeckLinkInput, (void**)&m_deckLinkInput);
    if (result != S_OK)
    {
        fprintf(stderr, "Could not obtain the Im_deckLinkInput interface - result = %08x\n", result);
        goto bail;
    }
    
    result = m_deckLinkInput->SetCallback( this );
    if (result != S_OK)
    {
        fprintf(stderr, "Could not set callback - result = %08x\n", result);
        goto bail;
    }
    
    // set to 8 bit YUV
    result = m_deckLinkInput->EnableVideoInput(bmdModeNTSC, bmdFormat8BitYUV, bmdVideoInputEnableFormatDetection);
    if (result != S_OK)
    {
        fprintf(stderr, "Could not enable video input - result = %08x\n", result);
        goto bail;
    }
    
    printf("Starting streams\n");
    
    result = m_deckLinkInput->StartStreams();
    if (result != S_OK)
    {
        fprintf(stderr, "Could not start capture - result = %08x\n", result);
        goto bail;
    }
    
    printf("Monitoring... Press <RETURN> to exit\n");
    
    // unlock when the image size is updated (hopefully)
    m_mutex.lock();
    
    return 0;
    
bail:
    
    if( deckLinkIterator )
        deckLinkIterator->Release();
    
    stop();
    return returnCode;
    
}


/* DeckLink */

HRESULT STDMETHODCALLTYPE DeckLinkCamera::QueryInterface (REFIID iid, LPVOID *ppv)
{
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE DeckLinkCamera::AddRef ()
{
    return ++m_refCount;
}

ULONG STDMETHODCALLTYPE DeckLinkCamera::Release ()
{
    ULONG newRefValue = --m_refCount;

    if (newRefValue == 0)
        ;
    
    return newRefValue;
}

struct FourCCNameMapping
{
    INT32_UNSIGNED fourcc;
    const char* name;
};

// Pixel format mappings
static FourCCNameMapping kPixelFormatMappings[] =
{
    { bmdFormat8BitYUV,        "8-bit YUV" },
    { bmdFormat10BitYUV,    "10-bit YUV" },
    { bmdFormat8BitARGB,    "8-bit ARGB" },
    { bmdFormat8BitBGRA,    "8-bit BGRA" },
    { bmdFormat10BitRGB,    "10-bit RGB" },
    { bmdFormat12BitRGB,    "12-bit RGB" },
    { bmdFormat12BitRGBLE,    "12-bit RGBLE" },
    { bmdFormat10BitRGBXLE,    "12-bit RGBXLE" },
    { bmdFormat10BitRGBX,    "10-bit RGBX" },
    { bmdFormatH265,        "H.265" },
    
    { 0, NULL }
};


static const char* getFourCCName(FourCCNameMapping* mappings, INT32_UNSIGNED fourcc)
{
    while (mappings->name != NULL)
    {
        if (mappings->fourcc == fourcc)
            return mappings->name;
        ++mappings;
    }
    
    return "Unknown";
}


HRESULT DeckLinkCamera::VideoInputFormatChanged (BMDVideoInputFormatChangedEvents notificationEvents,
                                                               IDeckLinkDisplayMode *newDisplayMode,
                                                               BMDDetectedVideoInputFormatFlags detectedSignalFlags)
{

    std::cout << "VideoInputFormatChanged" << std::endl;
    

    /** OpenCV wants 8-bit input; forcing it here needs a stream stop/start. */

    BMDPixelFormat pixelFormat = bmdFormat8BitYUV;
    STRINGOBJ displayModeString = NULL;

    if (notificationEvents & bmdVideoInputFieldDominanceChanged)
    {
        BMDFieldDominance fieldDominance;
        
        fieldDominance = newDisplayMode->GetFieldDominance();
        printf("Input field dominance changed to ");
        switch (fieldDominance) {
            case bmdUnknownFieldDominance:
                printf("unknown\n");
                break;
            case bmdLowerFieldFirst:
                printf("lower field first\n");
                break;
            case bmdUpperFieldFirst:
                printf("upper field first\n");
                break;
            case bmdProgressiveFrame:
                printf("progressive\n");
                break;
            case bmdProgressiveSegmentedFrame:
                printf("progressive segmented frame\n");
                break;
            default:
                break;
        }
    }
    
    

    if (notificationEvents & bmdVideoInputColorspaceChanged)
    {
        printf("Input color space changed to ");
        if (detectedSignalFlags & bmdDetectedVideoInputYCbCr422)
        {
            printf("YCbCr422 %u\n", bmdDetectedVideoInputYCbCr422);
            pixelFormat = bmdFormat8BitYUV;
        }
        else if (detectedSignalFlags & bmdDetectedVideoInputRGB444)
        {
            printf("RGB444\n");
            // 8-bit BGRA: OpenCV wants 8 bit, and dropping alpha (VideoInputFrameArrived) is the
            // cheapest conversion to BGR there is.
            pixelFormat = bmdFormat8BitBGRA;
        }
        else
        {
           printf("%" PRIu32 " %" PRIu32 "\n", detectedSignalFlags, bmdDetectedVideoInput10BitDepth );
           goto bail;
        }
    }

    if (notificationEvents & bmdVideoInputDisplayModeChanged)
    {
        std::string modeName;
        
        newDisplayMode->GetName(&displayModeString);
        StringToStdString(displayModeString, modeName);
        
        printf("Input display mode changed to: %s\n", modeName.c_str());
        STRINGFREE(displayModeString);
    }

    if( (notificationEvents & bmdVideoInputDisplayModeChanged) || (m_pixelFormat != pixelFormat) )
    {
        m_deckLinkInput->PauseStreams();

        m_deckLinkInput->EnableVideoInput(newDisplayMode->GetDisplayMode(), pixelFormat, bmdVideoInputEnableFormatDetection);
        m_pixelFormat = pixelFormat;

        m_deckLinkInput->FlushStreams();

        m_deckLinkInput->StartStreams();

        m_width = (int)newDisplayMode->GetWidth();
        m_height = (int)newDisplayMode->GetHeight();

        m_opencamera = true;

        m_mutex.unlock();

    }

    std::cout << "unlocking camera " << m_deckLink << " with size " << m_width << " " << m_height << std::endl;
bail:
    return S_OK;
}



    HRESULT STDMETHODCALLTYPE DeckLinkCamera::VideoInputFrameArrived( IDeckLinkVideoInputFrame* videoFrame, IDeckLinkAudioInputPacket* audioPacket )
{
    
    if( init_softlock )
    {
        printf("waiting for init\n");
        return S_OK;
    }
    
    if( !blackmagic )
    {
        std::cout << "not initialized?" << std::endl;
        return E_FAIL;
    }
    
    void* data = nullptr;
    
    if ( videoFrame->GetBytes(&data) == E_FAIL ){
        fprintf(stdout,"Fail obtaining the data from videoFrame\n");
        return E_FAIL;
    }
    
    if( data )
    {
        
        // Only the two 8-bit formats VideoInputFormatChanged requests; anything else is dropped
        // rather than read as the wrong layout.
        const BMDPixelFormat format = videoFrame->GetPixelFormat();
        const int rows = (int)videoFrame->GetHeight(), cols = (int)videoFrame->GetWidth();
        const size_t step = (size_t)videoFrame->GetRowBytes();
        cv::UMat mRGB;
        if (format == bmdFormat8BitYUV)
            cv::cvtColor(cv::Mat(rows, cols, CV_8UC2, data, step), mRGB, cv::COLOR_YUV2BGR_UYVY);
        else if (format == bmdFormat8BitBGRA)
            cv::cvtColor(cv::Mat(rows, cols, CV_8UC4, data, step), mRGB, cv::COLOR_BGRA2BGR);
        else
            return S_OK;
        
        applyFlip(mRGB);

        /**
                note: processFrameCallback may take ownership of Mat
         */
        if( blackmagic && m_processFrameCallback ){
            m_thread_pool->enqueue([&](cv::UMat _data){ m_processFrameCallback(_data);}, std::move(mRGB));
        }



    }
    
    return S_OK;
}

