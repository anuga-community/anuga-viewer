/*
  SWWViewer

  An OpenSceneGraph viewer for ANUGA .sww files.
  Copyright (C) 2004-2005, 2009 Geoscience Australia
*/

#include <iostream>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#endif

#include <osg/Group>
#include <osg/Material>
#include <osg/MatrixTransform>
#include <osg/Notify>
#include <osg/PositionAttitudeTransform>
#include <osg/StateAttribute>
#include <osgDB/FileNameUtils>
#include <osgDB/FileUtils>
#include <osgDB/ReadFile>
#include <osgDB/WriteFile>
#include <osgViewer/ViewerEventHandlers>
#include <osgText/Text>
#include <osgUtil/LineSegmentIntersector>

#include <osgGA/TrackballManipulator>
#include <osgGA/FlightManipulator>
#include <osgGA/DriveManipulator>
#include <osgGA/KeySwitchMatrixManipulator>
#include <osgGA/StateSetManipulator>
#include <osgGA/AnimationPathManipulator>
#include <osgGA/TerrainManipulator>

#include <project.h>
#include <swwreader.h>
#include <bedslope.h>
#include <keyboardeventhandler.h>
#include <directionallight.h>
#include <state.h>
#include <watersurface.h>
#include <flowoverlay.h>
#include <osg/LineWidth>
#include <osg/Depth>
#include <customargumentparser.h>

#include <sstream>
#include <limits>
#include <osg/DisplaySettings>
#include "skybox.h"
#include "anugahud.h"
#include "linegraph.h"
#include "customviewer.h"
#include "osmtexture.h"

// prototypes
extern const char* version();

unsigned int playback_index = 0;

static const char * S_VIEWER_TITLE = "ANUGA Viewer";

AnugaHUD * g_hud = NULL;

// Return a "nice" round step size for a given data range (targets ~8 intervals).
static float niceStep(float range)
{
	if (range <= 0.0f) return 1.0f;
	float raw  = range / 8.0f;
	float mag  = powf(10.0f, floorf(log10f(raw)));
	float norm = raw / mag;
	float step = (norm < 1.5f) ? 1.0f : (norm < 3.5f) ? 2.0f : (norm < 7.5f) ? 5.0f : 10.0f;
	return step * mag;
}

// Smallest value in {1,2,5}×10^n that is >= v (for initial max and zoom-out).
static float niceUp(float v)
{
	if (v <= 0.0f) return 1.0f;
	float mag  = powf(10.0f, floorf(log10f(v)));
	float norm = v / mag;
	if (norm <= 1.0f + 1e-5f) return 1.0f * mag;
	if (norm <= 2.0f + 1e-5f) return 2.0f * mag;
	if (norm <= 5.0f + 1e-5f) return 5.0f * mag;
	return 10.0f * mag;
}

// Next value in {1,2,5}×10^n strictly above v.
static float niceNext(float v)
{
	if (v <= 0.0f) return 0.1f;
	float mag  = powf(10.0f, floorf(log10f(v)));
	float norm = v / mag;
	if (norm < 1.0f - 1e-5f) return 1.0f * mag;
	if (norm < 2.0f - 1e-5f) return 2.0f * mag;
	if (norm < 5.0f - 1e-5f) return 5.0f * mag;
	return 10.0f * mag;
}

// Keep the HUD colour bar's title and labels in step with the scale actually
// applied to the water. Cheap to call every frame: the HUD ignores calls that
// change nothing. In flat-blue mode no ramp is in use, so the bar is hidden.
static void updateColorBar(SWWReader * sww)
{
	ColorMode cm = sww->getColorMode();
	switch (cm)
	{
		case CM_BLUE:
			g_hud->setIntensityScale("", "", 0.0f, 1.0f, false);
			break;
		case CM_DEPTH: case CM_MAX_DEPTH:
			g_hud->setIntensityScale(cm == CM_MAX_DEPTH ? "max depth" : "depth", "m",
			                         0.0f, sww->getHeightMax());
			break;
		case CM_SPEED: case CM_MAX_SPEED:
			g_hud->setIntensityScale(cm == CM_MAX_SPEED ? "max speed" : "speed", "m/s",
			                         0.0f, sww->getSpeedMax());
			break;
		case CM_MOMENTUM: case CM_MAX_MOMENTUM:
			g_hud->setIntensityScale(cm == CM_MAX_MOMENTUM ? "max momentum" : "momentum", "m^2/s",
			                         0.0f, sww->getMomentumMax());
			break;
		default: // CM_STAGE, CM_MAX_STAGE
			g_hud->setIntensityScale(cm == CM_MAX_STAGE ? "max stage" : "stage", "m",
			                         sww->getStageOffset(),
			                         sww->getStageOffset() + sww->getStageHeightMax());
			break;
	}
}


// Previous value in {1,2,5}×10^n strictly below v.
static float nicePrev(float v)
{
	if (v <= 0.1f + 1e-6f) return 0.1f;
	float mag  = powf(10.0f, floorf(log10f(v)));
	float norm = v / mag;
	if (norm > 5.0f + 1e-5f) return 5.0f * mag;
	if (norm > 2.0f + 1e-5f) return 2.0f * mag;
	if (norm > 1.0f + 1e-5f) return 1.0f * mag;
	return 5.0f * (mag * 0.1f);
}

// Wet-depth threshold ladder (metres): a 1-5-10 progression starting at 1 mm.
// Used by the a/A keys so the threshold steps off -> 0.001 -> 0.005 -> 0.01 ->
// 0.05 -> 0.1 -> ... rather than the coarser {1,2,5} niceNext/nicePrev sequence.
static const float kWetDepthLadder[] =
	{0.001f, 0.005f, 0.01f, 0.05f, 0.1f, 0.5f, 1.0f, 5.0f, 10.0f};
static const int kWetDepthLadderN = (int)(sizeof(kWetDepthLadder)/sizeof(kWetDepthLadder[0]));

// Next ladder value strictly above v (clamped to the top of the ladder).
static float wetDepthNext(float v)
{
	for (int i = 0; i < kWetDepthLadderN; i++)
		if (kWetDepthLadder[i] > v * 1.0001f) return kWetDepthLadder[i];
	return kWetDepthLadder[kWetDepthLadderN - 1];
}

// Previous ladder value strictly below v; returns 0 (off) once below 1 mm.
static float wetDepthPrev(float v)
{
	if (v <= kWetDepthLadder[0] * 1.0001f) return 0.0f;
	for (int i = kWetDepthLadderN - 1; i >= 0; i--)
		if (kWetDepthLadder[i] < v * 0.9999f) return kWetDepthLadder[i];
	return 0.0f;
}

// Snap v to the nearest multiple of step (avoids float drift after repeated nudges).
static float snapToStep(float v, float step)
{
	if (step <= 0.0f) return v;
	return roundf(v / step) * step;
}

// Round stage range outward to nice values and apply to sww.
static void applyNiceStageRange(SWWReader* sww, float minWet, float maxWet)
{
	float step   = niceStep(maxWet - minWet);
	float niceMin = floorf(minWet / step) * step;
	float niceMax = ceilf(maxWet  / step) * step;
	if (niceMax <= niceMin) niceMax = niceMin + step;
	sww->setStageOffset(niceMin);
	sww->setStageHeightMax(niceMax - niceMin);
}

// OSG's StandardManipulator calls home() on every RESIZE event, which causes
// the view to jump to the home position when toggling fullscreen.  Override
// handle() to silently drop RESIZE so the camera stays where the user left it.
class TerrainManipulatorNoHomeOnResize : public osgGA::TerrainManipulator {
public:
	bool handle(const osgGA::GUIEventAdapter& ea, osgGA::GUIActionAdapter& us) override {
		if (ea.getEventType() == osgGA::GUIEventAdapter::RESIZE)
			return false;
		return osgGA::TerrainManipulator::handle(ea, us);
	}
};




/**
 * Write captured frames, choosing the format to match the background.
 *
 * Once the framebuffer carries an alpha channel OSG captures GL_RGBA, and the
 * JPEG writer refuses that outright -- it produces a zero-byte file and no
 * error.  So for opaque runs the alpha is dropped here and the frame is still
 * written as JPEG; only transparent runs need PNG.
 */
class WriteFrame : public osgViewer::ScreenCaptureHandler::CaptureOperation
{
public:
   WriteFrame(const std::string& dir) : _dir(dir), _index(0), _transparent(false) {}

   void setTransparent(bool t) { _transparent = t; }

   virtual void operator () (const osg::Image& image, const unsigned int context_id)
   {
      osg::ref_ptr<const osg::Image> out = &image;

      if( !_transparent && image.getPixelFormat() == GL_RGBA )
      {
         osg::ref_ptr<osg::Image> rgb = new osg::Image;
         rgb->allocateImage( image.s(), image.t(), 1, GL_RGB, GL_UNSIGNED_BYTE );
         for( int row = 0; row < image.t(); ++row )
         {
            const unsigned char* src = image.data( 0, row );
            unsigned char* dst = rgb->data( 0, row );
            for( int col = 0; col < image.s(); ++col, src += 4, dst += 3 )
            {
               dst[0] = src[0];  dst[1] = src[1];  dst[2] = src[2];
            }
         }
         out = rgb.get();
      }

      std::stringstream name;
      name << _dir << "/frame_" << context_id << "_" << _index++
           << (_transparent ? ".png" : ".jpg");

      if( osgDB::writeImageFile( *out, name.str() ) )
         std::cout << "Saved " << name.str() << std::endl;
      else
         std::cout << "Failed to write " << name.str() << std::endl;
   }

private:
   std::string _dir;
   unsigned int _index;
   bool _transparent;
};


/**
 * Apply the background state: transparent means a zero-alpha clear colour and
 * the skybox switched off, opaque restores both.
 */
// A line drawn on the model: the flow hydrograph's (Ctrl+Alt+click, magenta)
// or a section's (Ctrl+Shift+click, orange).  A coloured line with a dark halo
// and a cross at each point, lifted clear of the surface it was picked on.
// Empty when no line is set.  With a path (a section once it is read), the
// line follows that path instead of going straight between the points, so
// it stays above the surface where the surface rises between two points
// (the water stepping down at a riverwall hid a straight segment).
static osg::Geode* makeHydroMarker()
{
	osg::Geode* g = new osg::Geode;
	g->setName("hydrographline");
	osg::StateSet* ss = g->getOrCreateStateSet();
	ss->setMode(GL_LIGHTING, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	ss->setMode(GL_BLEND, osg::StateAttribute::OFF);
	ss->setTextureMode(0, GL_TEXTURE_2D, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	ss->setTextureMode(1, GL_TEXTURE_2D, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	return g;
}

static void setHydroMarker(osg::Geode* g, const std::vector<osg::Vec3>& pts, float lift, float tick,
                           const osg::Vec4& colour = osg::Vec4(1.0f, 0.2f, 1.0f, 1),
                           const std::vector<osg::Vec3>* path = NULL)
{
	g->removeDrawables(0, g->getNumDrawables());
	if (pts.empty()) return;
	osg::ref_ptr<osg::Vec3Array> v = new osg::Vec3Array;
	const bool along = path && path->size() >= 2;
	for (size_t k = 0; k < pts.size(); k++)
	{
		osg::Vec3 p = pts[k] + osg::Vec3(0, 0, lift);
		v->push_back(p - osg::Vec3(tick, 0, 0)); v->push_back(p + osg::Vec3(tick, 0, 0));
		v->push_back(p - osg::Vec3(0, tick, 0)); v->push_back(p + osg::Vec3(0, tick, 0));
		if (!along && k + 1 < pts.size()) { v->push_back(p); v->push_back(pts[k + 1] + osg::Vec3(0, 0, lift)); }
	}
	if (along)
		for (size_t k = 0; k + 1 < path->size(); k++)
		{
			v->push_back((*path)[k] + osg::Vec3(0, 0, lift));
			v->push_back((*path)[k + 1] + osg::Vec3(0, 0, lift));
		}
	const float widths[2] = { 5.0f, 2.5f };
	const osg::Vec4 colours[2] = { osg::Vec4(0, 0, 0, 1), colour };
	for (int pass = 0; pass < 2; pass++)
	{
		osg::Geometry* geom = new osg::Geometry;
		geom->setVertexArray(v.get());
		osg::Vec4Array* c = new osg::Vec4Array;
		c->push_back(colours[pass]);
		geom->setColorArray(c, osg::Array::BIND_OVERALL);
		geom->addPrimitiveSet(new osg::DrawArrays(osg::PrimitiveSet::LINES, 0, v->size()));
		osg::StateSet* ss = geom->getOrCreateStateSet();
		ss->setAttributeAndModes(new osg::LineWidth(widths[pass]), osg::StateAttribute::ON);
		ss->setRenderBinDetails(22 + pass, "RenderBin");
		if (pass == 1)
		{
			osg::Depth* d = new osg::Depth;
			d->setFunction(osg::Depth::LEQUAL);
			ss->setAttributeAndModes(d, osg::StateAttribute::ON);
		}
		g->addDrawable(geom);
	}
}

static void applyBackground(CustomViewer& viewer, osg::Switch * sky_switch,
                            bool transparent)
{
   if (transparent)
   {
      viewer.getCamera()->setClearColor( osg::Vec4(0.0f, 0.0f, 0.0f, 0.0f) );
      if (sky_switch) sky_switch->setAllChildrenOff();
   }
   else
   {
      viewer.getCamera()->setClearColor( osg::Vec4(DEF_BACKGROUND_COLOUR) );
      if (sky_switch) sky_switch->setAllChildrenOn();
   }
}


int main( int argc, char **argv )
{
#ifdef _WIN32
   // Set OSG_LIBRARY_PATH to the exe's own directory so OSG finds the bundled
   // osgPlugins-* directory when the exe is launched directly (not via bat file).
   if (!getenv("OSG_LIBRARY_PATH")) {
      char exePath[MAX_PATH];
      if (GetModuleFileNameA(NULL, exePath, MAX_PATH)) {
         std::string exeDir = osgDB::getFilePath(std::string(exePath));
         if (!exeDir.empty()) {
            std::string envStr = "OSG_LIBRARY_PATH=" + exeDir;
            _putenv(envStr.c_str());
         }
      }
   }
#endif

   // use an ArgumentParser object to manage the program arguments.
   // this custom version detects if the last argument is a macro file
   // and modifies the argument list accordingly so the following code works ...
   CustomArgumentParser arguments( &argc, argv );

   // A transparent background needs an alpha channel in the framebuffer, and
   // that has to be asked for before any graphics context is created.  Without
   // it the clear colour's alpha is discarded and every captured pixel comes
   // back opaque, silently.
   osg::DisplaySettings::instance()->setMinimumNumAlphaBits(8);

   // construct the viewer.
   CustomViewer viewer(arguments);

   osgViewer::ScreenCaptureHandler * cap_handler = new osgViewer::ScreenCaptureHandler;
   cap_handler->setKeyEventTakeScreenShot('O');
   viewer.addEventHandler(cap_handler); 

   // animation
   StateList statelist;
   bool playbackmode;
   bool recordingmode = false;
   bool savemovie = false;
   bool loop = false;
   std::string moviedir("screenshots");	// default screenshot directory

   if( arguments.isSWM() )
   {
	  playbackmode = true;
	  statelist.read( arguments.getFilename() );
	  if( arguments.read("-movie", moviedir) )	// choose a different folder
	  {
		 savemovie = true;  // flag to store frames and quit ...
	  }
	  if( arguments.read("-loop") ) 
	  {
		 loop = true;
	  }
   }
   else
   {
	  playbackmode = false;
	  savemovie = false;
	  loop = true;  // playback in none macro mode should loop (otherwise you don't get a chance to save)
   }

   // Transparent background: no sky, a fully transparent clear colour, and
   // screenshots written as PNG since JPEG cannot carry an alpha channel.
   // The 'B' key toggles it at runtime.
   bool transparent_bg = arguments.read("-transparent");

   // Window size, e.g. -window 1920x1080.  Also sets the size of -movie frames.
   unsigned int winW = 0, winH = 0;
   std::string winstr;
   if( arguments.read("-window", winstr) )
   {
	  if( sscanf(winstr.c_str(), "%ux%u", &winW, &winH) != 2 || winW == 0 || winH == 0 )
	  {
		 std::cout << "Bad -window value '" << winstr << "', expected WIDTHxHEIGHT (e.g. 1280x720)" << std::endl;
		 return 1;
	  }
   }

   // setup screenshot location
   osgDB::makeDirectory( moviedir );
   osg::ref_ptr<WriteFrame> capture_op = new WriteFrame( moviedir );
   capture_op->setTransparent( transparent_bg );
   cap_handler->setCaptureOperation( capture_op.get() );

   // Compact viewer help — show our options and key bindings without OSG boilerplate
   if( arguments.read("-help") || arguments.read("--help") || arguments.read("-h") )
   {
      std::cout <<
         "Usage: anuga_viewer [options] file.sww\n"
         "       anuga_viewer [options] file.swm\n"
         "\n"
         "Options:\n"
         "  -texture <file>               Bedslope texture image (overrides auto tile fetch)\n"
         "  -maptiles osm|satellite|none  Map tile source when SWW has UTM zone (default: osm)\n"
         "  -epsg <int>                   Override/set UTM projection (e.g. 32755 = UTM zone 55S,\n"
         "                                7856 = GDA2020 / MGA zone 56). Accepted codes:\n"
         "                                  32601-32660  WGS 84 / UTM north zone 1-60\n"
         "                                  32701-32760  WGS 84 / UTM south zone 1-60\n"
         "                                  7846-7859    GDA2020 / MGA zone 46-59\n"
         "                                  28348-28358  GDA94 / MGA zone 48-58\n"
         "                                  20348-20358  AGD84 / AMG zone 48-58\n"
         "                                  20248-20258  AGD66 / AMG zone 48-58\n"
         "                                Takes precedence over the epsg/zone attributes in\n"
         "                                the SWW; use it for files that lack them entirely,\n"
         "                                or whose projection is recorded wrongly.\n"
         "  -scale <float>                Initial vertical exaggeration (default: 1.0)\n"
         "  -tps <float>                  Timesteps per second (default: 10)\n"
         "  -fps <float>                  Max display frame rate (default: 30)\n"
         "  -hmin <float>                 Depth below which water is transparent\n"
         "  -hmax <float>                 Depth above which water is fully opaque\n"
         "  -alphamin <float 0-1>         Transparency at hmin\n"
         "  -alphamax <float 0-1>         Maximum transparency\n"
         "  -wetdepth <float>             Depth (m) at which water reaches full opacity;\n"
         "                                water shallower than this ramps from transparent\n"
         "                                to opaque (useful for rain-on-grid). a/A keys adjust.\n"
         "  -speedmax <float>             Speed colour scale maximum (m/s)\n"
         "  -momentummax <float>          Momentum colour scale maximum (m^2/s)\n"
         "  -stagemin <float>             Stage colour scale minimum elevation (m)\n"
         "  -cullangle <float 0-90>       Cull triangles steeper than this angle\n"
         "  -lightpos x,y,z              Directional light position (default: 1,1,1)\n"
         "  -nosky                        Disable skybox\n"
         "  -transparent                  Transparent background: no sky, zero-alpha clear\n"
         "                                colour, screenshots written as PNG with alpha.\n"
         "                                Toggle at runtime with B.\n"
         "  -window <W>x<H>               Window size in pixels, e.g. 1280x720 (default:\n"
         "                                3/4 of the screen). Also the -movie frame size.\n"
         "  -force                        Load even if the file looks too large for free memory\n"
         "  -flow arrows|streamlines      Start with velocity arrows or streamlines shown (key u)\n"
         "  -flowspacing <px>             Screen pixels between arrows (streamlines half\n"
         "                                that); they follow the zoom (default 36; keys n / N)\n"
         "  -hydroline x0,y0,x1,y1        Flow hydrograph across this line, in the .sww's\n"
         "                                own x/y (same as Ctrl+Alt+clicking the two ends)\n"
         "  -sectionline x0,y0,x1,y1[,...] Section along this line (2 or more points), in the\n"
         "                                .sww's own x/y (same as Ctrl+Shift+clicking them)\n"
         "  -movie <dir>                  Export frames to directory (use with .swm)\n"
         "  -loop                         Loop .swm playback\n"
         "  -version                      Print revision number\n"
         "  --osg-help                    Show full OSG options and environment variables\n"
         "\n"
         "Keyboard shortcuts:\n"
         "  Space          Pause / resume\n"
         "  v / V          Cycle colour mode forward / backward\n"
         "                   (blue / stage / depth / speed / momentum /\n"
         "                    max depth / max speed / max momentum / max stage)\n"
         "  [ / ]          Decrease / increase colour scale right endpoint\n"
         "  { / }          Decrease / increase colour scale left endpoint (stage modes)\n"
         "  , / .          Pan colour scale range left / right (stage modes)\n"
         "  a / A          Decrease / increase shallow-water opacity threshold\n"
         "  z / Z          Decrease / increase vertical exaggeration by 50%\n"
         "  t              Cycle view mode: landscape → colour (osm) → colour (satellite)\n"
         "  B              Toggle transparent background (screenshots become PNG)\n"
         "  q              Cycle data source: vertex → centroid → faceted\n"
         "  w              Cycle wireframe modes\n"
         "  g              Cycle grid / colour bar overlay\n"
         "  c              Toggle steep-triangle culling\n"
         "  b              Toggle backface culling\n"
         "  l              Toggle lighting\n"
         "  i              Cycle information HUD: full → minimal → off\n"
         "  u              Cycle velocity overlay: off → arrows → streamlines\n"
         "  n / N          Fewer / more velocity arrows or streamlines\n"
         "  h              Toggle help panel\n"
         "  x              Reset camera\n"
         "  r              Reset animation to timestep 0\n"
         "  1              Start / stop recording camera path\n"
         "  2              Play / stop recorded macro\n"
         "  3              Save macro as movie.swm\n"
         "  O              Screenshot\n"
         "  Shift+arrows   Pan camera\n"
         "  Shift+LMB      Show timeseries for clicked point\n"
         "  Ctrl+Alt+LMB   Click two points: flow hydrograph across the line between them\n"
         "                 (m3/s, or L/s under 1 m3/s; positive = left to right)\n"
         "  Ctrl+Shift+LMB Add a section point: ground, water now and peak water along\n"
         "                 the line (a cross section, or a long section with more points)\n"
         "  Escape         Quit\n";
      return 0;
   }

   if( arguments.read("--osg-help") )
   {
      arguments.getApplicationUsage()->write(std::cout, osg::ApplicationUsage::HELP_ALL);
      return 0;
   }


   // same for version info
   if( arguments.read("-version") )
   {
	  std::cout << version() << std::endl;
	  return 1;
   }


   // last argument is either an sww file or an swm macro recording
   int lastarg = arguments.argc()-1;
   std::string swwfile = arguments.argv()[lastarg];
   arguments.remove(lastarg);
   if( osgDB::getLowerCaseFileExtension(swwfile) != std::string("sww") )
   {
	  std::cout << "Require last argument be an .sww/.swm file ... quitting" << std::endl;
	  return 1; 
   }

   // Check before loading.  A mesh that doesn't fit doesn't fail cleanly: the machine
   // swaps until the desktop locks up, and GPU buffers on an integrated GPU come out of
   // the same RAM, so per-process limits don't catch it.
   {
	  const bool force = arguments.read("-force");
	  const unsigned long long need = SWWReader::estimateLoadBytes(swwfile);
	  const unsigned long long avail = SWWReader::availableMemoryBytes();
	  if (need > 0 && avail > 0 && need > avail)
	  {
		 const double GB = 1024.0 * 1024.0 * 1024.0;
		 std::cout << swwfile << " needs about " << need / GB << " GB of memory to display but only "
		           << avail / GB << " GB is available." << std::endl;
		 if (!force)
		 {
			std::cout << "Not loading it, because running out of memory can freeze the whole machine.\n"
			          << "Close other programs and try again, or use -force to load it anyway." << std::endl;
			return 1;
		 }
	  }
   }

   SWWReader *sww = new SWWReader(swwfile);
   if (sww->isValid() == false)
   {
	  std::cout << "Unable to load " << swwfile << " ... is this really an .sww file?" << std::endl;
	  return 1;
   }


   // need swollen binary directory which contains resource images
   char *ptr = getenv( "SWOLLEN_BINDIR" );
   if (ptr)
	  sww->setSwollenDir( std::string(ptr) );
   else if( osgDB::getFilePath(argv[0]) == "" )
	  sww->setSwollenDir( std::string(".") );
   else
	  sww->setSwollenDir( osgDB::getFilePath(argv[0]) );
   std::cout << "SWOLLEN_BINDIR = " << sww->getSwollenDir() << std::endl;


   // default arguments and command line parameters
   float tmpfloat, tps, vscale, maxFps;
   if( !arguments.read("-tps", tps) || tps <= 0.0 ) tps = DEF_TPS;
   if( !arguments.read("-fps", maxFps) || maxFps <= 0.0 ) maxFps = 30.0f;
   if( !arguments.read("-scale", vscale) ) vscale = 1.0;
   if( arguments.read("-hmin",tmpfloat) ) sww->setHeightMin( tmpfloat );
   // -hmax and -stagemin are read now but applied AFTER loadBedslopeVertexArray so they
   // override the auto-detected values (stageoffset=zmin, stageheightmax=zrange).
   float userHmax = 1.0f;    bool hasHmax     = arguments.read("-hmax",     userHmax);
   float userStageMin = 0.0f; bool hasStageMin = arguments.read("-stagemin", userStageMin);
   if( arguments.read("-alphamin",tmpfloat) ) sww->setAlphaMin( tmpfloat );
   if( arguments.read("-alphamax",tmpfloat) ) sww->setAlphaMax( tmpfloat );
   if( arguments.read("-wetdepth",tmpfloat) ) sww->setWetDepth( tmpfloat );
   if( arguments.read("-cullangle",tmpfloat) ) sww->setCullAngle( tmpfloat );
   bool hasSpeedMax = arguments.read("-speedmax", tmpfloat);
   if (hasSpeedMax) sww->setSpeedMax(tmpfloat);
   bool hasMomMax = arguments.read("-momentummax", tmpfloat);
   if (hasMomMax) sww->setMomentumMax(tmpfloat);

   // t-key texture modes: each entry is an (image, HUD label) pair.
   // Mode 0 is always "colour" (no texture, brown bedslope).
   // Modes 1+ are map tiles or user-supplied textures, populated below.
   struct TexEntry { osg::ref_ptr<osg::Image> img; std::string label; };
   std::vector<TexEntry> texModes;
   texModes.push_back({nullptr, "colour"});   // mode 0: brown bedslope, always available

   std::string maptiles = "osm";
   arguments.read("-maptiles", maptiles);

   // -epsg overrides (or supplies) the UTM zone embedded in the SWW file.
   int epsgCode = 0;
   if (arguments.read("-epsg", epsgCode) || arguments.read("--epsg", epsgCode))
   {
      int zone = 0; bool south = false; const char *crsName = "";
      if (SWWReader::epsgToUTM(epsgCode, zone, south, crsName))
      {
         sww->setUTMZone(zone);
         sww->setSouthernHemisphere(south);
         std::cout << "[epsg] " << crsName << " zone " << zone << (south ? "S" : "N")
                   << " (EPSG:" << epsgCode << ")\n";
      }
      else
         std::cerr << "[epsg] unrecognised code " << epsgCode << " — expected "
                   << "32601-32660 / 32701-32760 (WGS 84 UTM), "
                   << "7846-7859 (GDA2020 MGA), 28348-28358 (GDA94 MGA), "
                   << "20348-20358 (AGD84 AMG) or 20248-20258 (AGD66 AMG)\n";
   }

   std::string userTexture;
   if( arguments.read("-texture", userTexture) )
   {
      // User-supplied static texture: single extra mode.
      sww->setBedslopeTexture(userTexture);   // sets up UV coords via GDAL
      osg::ref_ptr<osg::Image> img = osgDB::readImageFile(userTexture);
      if (img.valid())
         texModes.push_back({img, "map"});
   }
   else if ( maptiles != "none" && sww->getUTMZone() > 0 )
   {
      // Auto-fetch OSM and/or satellite tiles.  Both share the same UTM extent
      // so UV coords computed from the first successful fetch apply to both.
      std::string swwDir = osgDB::getFilePath(sww->getSWWFilename());
      if (swwDir.empty()) swwDir = ".";
      std::string base = swwDir + "/" + osgDB::getStrippedName(sww->getSWWFilename());

      // Embed zone in filename so a changed zone (e.g. via -epsg) regenerates the texture
      // rather than reusing a stale cached jpg built from the wrong zone's tiles.
      std::string zoneSuffix = "_z" + std::to_string(sww->getUTMZone())
                             + (sww->isSouthernHemisphere() ? "S" : "N");

      // Both textures cover the same UTM extent so they share one georef file.
      std::string georefPath = base + zoneSuffix + ".georef";

      std::string osmPath = fetchMapTexture(sww, base + zoneSuffix + "_osm.jpg", georefPath, MapTileSource::OSM);
      std::string satPath = fetchMapTexture(sww, base + zoneSuffix + "_satellite.jpg", georefPath, MapTileSource::SATELLITE);

      // Register whichever tile arrived first to populate UV coords in swwreader.
      if (!osmPath.empty())
         sww->setBedslopeTexture(osmPath, georefPath);
      else if (!satPath.empty())
         sww->setBedslopeTexture(satPath, georefPath);

      if (!osmPath.empty())
      {
         osg::ref_ptr<osg::Image> img = osgDB::readImageFile(osmPath);
         if (img.valid()) texModes.push_back({img, "osm"});
      }
      if (!satPath.empty())
      {
         osg::ref_ptr<osg::Image> img = osgDB::readImageFile(satPath);
         if (img.valid()) texModes.push_back({img, "satellite"});
      }
   }

   // root node
   osg::Group* rootnode = new osg::Group;

   // transform
   osg::PositionAttitudeTransform* model = new osg::PositionAttitudeTransform;
   model->setName("position_attitude_transform");

   // enscapsulates OpenGL state
   osg::StateSet* rootStateSet = new osg::StateSet;

   // Bedslope geometry
   BedSlope* bedslope = new BedSlope(sww);

   // Water geometry
   WaterSurface* water = new WaterSurface(sww);
   water->setEnvMapEnabled(true);   // CM_BLUE (default) uses sphere map for reflective look

   // Velocity arrows / streamlines over the water (key u)
   FlowOverlay* flow = new FlowOverlay(sww);
   {
	  std::string flowstr;
	  if (arguments.read("-flow", flowstr))
	  {
		 if (flowstr == "arrows") flow->setMode(FlowOverlay::FLOW_ARROWS);
		 else if (flowstr == "streamlines") flow->setMode(FlowOverlay::FLOW_STREAMLINES);
		 else if (flowstr != "off")
			osg::notify(osg::WARN) << "Unknown -flow \"" << flowstr << "\" (arrows, streamlines or off)" << std::endl;
	  }
	  float flowspacing;
	  if (arguments.read("-flowspacing", flowspacing)) flow->setSpacing(flowspacing);
   }
   std::string hydrolinestr;   // -hydroline x0,y0,x1,y1, applied once the mesh is loaded
   arguments.read("-hydroline", hydrolinestr);
   std::string sectionlinestr; // -sectionline x0,y0,x1,y1[,...], likewise
   arguments.read("-sectionline", sectionlinestr);

   // Heads Up Display (text overlay)
   g_hud = new AnugaHUD();
   g_hud->setTitle(S_VIEWER_TITLE);

   // --- initial HUD status line values
	g_hud->setStatus("recorder", arguments.isSWM() ? "playback" : "paused");
	g_hud->setStatus("background", transparent_bg ? "transparent (.png)" : "sky (.jpg)");
	g_hud->setStatus("filename", swwfile);
	g_hud->setStatus("culling", water->getCulling() ? "on" : "off");
	g_hud->setStatus("wireframe", "off");
	g_hud->setStatus("color", "blue");
	g_hud->setStatus("flow", flow->statusText());
	g_hud->setStatus("hydrograph", "Ctrl+Alt+click two points");
	g_hud->setStatus("section", "Ctrl+Shift+click points along a line");
	g_hud->setStatus("data", sww->hasCentroidData() ? "vertex" : "vertex (only)");
	// texMode indexes into texModes[]; always start at 0 (colour, no bedslope texture).
	int texMode = 0;
	g_hud->setStatus("mode", texModes[0].label);
	{
		char buf[32];
		snprintf(buf, sizeof(buf), "%.2fx", vscale);
		g_hud->setStatus("vscale", std::string(buf));
	}
	{
		char buf[48];
		float wd = sww->getWetDepth();
		if (wd > 0.0f)
			snprintf(buf, sizeof(buf), "0-%.3g m", wd);
		else
			snprintf(buf, sizeof(buf), "off");
		g_hud->setStatus("wetdepth", std::string(buf));
	}

   // Lighting
   DirectionalLight* light = new DirectionalLight(rootStateSet);
   light->setPosition( osg::Vec3(1,1,1) );  // z is up

   std::string lightposstr;
   while (arguments.read("-lightpos",lightposstr))
   {
	  float x, y, z;
	  int count = sscanf( lightposstr.c_str(), "%f,%f,%f", &x, &y, &z );
	  if( count == 3 ) light->setPosition( osg::Vec3(x,y,z) );  // z is up
	  else osg::notify(osg::WARN) << "Invalid bedslope light position \"" << lightposstr << "\"" << std::endl;
   }

   // scenegraph hierarchy
   rootnode->setStateSet(rootStateSet);
   rootnode->addChild( g_hud->get() );
   rootnode->addChild( light->get() );
   rootnode->addChild(model);
   model->addChild( bedslope->get() );
   model->addChild( water->get() );
   model->addChild( flow->get() );
   osg::Geode* hydroMarker = makeHydroMarker();
   model->addChild( hydroMarker );
   std::vector<osg::Vec3> hydroPts;   // Ctrl+Alt+clicked line, model coordinates
   bool hydroShown = false;           // the graph shows the line's hydrograph

   // A section (Ctrl+Shift+click): ground, water now and peak water along a
   // polyline, read for every timestep once, then redrawn as the animation runs.
   osg::Geode* sectionMarker = makeHydroMarker();
   sectionMarker->setName("sectionline");
   model->addChild( sectionMarker );
   const osg::Vec4 SECTION_COLOUR(1.0f, 0.55f, 0.0f, 1.0f);
   std::vector<osg::Vec3> sectionPts;   // model coordinates
   bool sectionShown = false;           // the graph shows the section
   SWWReader::SectionProfile section;
   std::vector<float> sectionPeak;      // highest water over the run at each sample (NaN: never wet)
   float sectionYMin = 0.0f, sectionYMax = 1.0f;
   unsigned int sectionStep = (unsigned int)-1;   // the timestep the graph shows
   const float SECTION_WET = 0.001f;    // m: shallower is drawn as dry, as the velocity overlay

   auto markerSize = [&](float& lift, float& tick)
   {
				float xmn, xmx, ymn, ymx;
				sww->getModelXYBounds(xmn, xmx, ymn, ymx);
				tick = 0.003f * osg::maximum(xmx - xmn, ymx - ymn);   // half-width of the cross at each point
				lift = 0.05f * sww->getModelScale();
   };

   auto clearSection = [&]()
   {
				if (sectionPts.empty() && !sectionShown) return;
				if (sectionShown) g_hud->setTimeSeriesData(new osg::FloatArray, 1.0f, "", "");
				sectionPts.clear();
				sectionShown = false;
				setHydroMarker(sectionMarker, sectionPts, 0, 0);
				g_hud->setStatus("section", "Ctrl+Shift+click points along a line");
   };

   auto showSection = [&](unsigned int ts)
   {
				size_t N = section.dist.size();
				std::vector<LineGraph::Series> series(3);
				series[0].name = "ground"; series[0].colour = osg::Vec4(0.80f, 0.60f, 0.35f, 1); series[0].width = 2.5f; series[0].dashed = false;
				series[1].name = "water";  series[1].colour = osg::Vec4(0.25f, 0.80f, 1.0f, 1);  series[1].width = 2.5f; series[1].dashed = false;
				series[2].name = "peak";   series[2].colour = osg::Vec4(0.70f, 0.90f, 1.0f, 1);  series[2].width = 1.5f; series[2].dashed = true;
				const float nan = std::numeric_limits<float>::quiet_NaN();
				for (size_t i = 0; i < N; i++)
				{
					float g = section.groundAt(ts, i), w = section.stageAt(ts, i);
					series[0].y.push_back(g);
					series[1].y.push_back(w - g > SECTION_WET ? w : nan);
				}
				series[2].y = sectionPeak;
				char title[64];
				snprintf(title, sizeof(title), "Section at t = %g s", sww->getTime(ts));
				g_hud->setProfileData(title, section.dist, series, sectionYMin, sectionYMax, 1, 0);
				sectionStep = ts;
   };

   auto clearHydro = [&]()
   {
				if (hydroPts.empty() && !hydroShown) return;
				if (hydroShown) g_hud->setTimeSeriesData(new osg::FloatArray, 1.0f, "", "");
				hydroPts.clear();
				hydroShown = false;
				setHydroMarker(hydroMarker, hydroPts, 0, 0);
				g_hud->setStatus("hydrograph", "Ctrl+Alt+click two points");
   };

   // Add a point to the section line; from the second on, read and show it.
   auto addSectionPoint = [&](const osg::Vec3& pt, unsigned int ts)
   {
				clearHydro();   // one line, one graph at a time
				sectionPts.push_back(pt);
				float lift, tick;
				markerSize(lift, tick);
				setHydroMarker(sectionMarker, sectionPts, lift, tick, SECTION_COLOUR);
				if (sectionPts.size() == 1)
				{
					g_hud->setStatus("section", "first point set, Ctrl+Shift+click the next");
					return;
				}
				size_t crossed = 0;
				if (!sww->getSection(sectionPts, section, crossed))
				{
					g_hud->setStatus("section", "the line crosses no triangle");
					if (sectionShown) g_hud->setTimeSeriesData(new osg::FloatArray, 1.0f, "", "");
					sectionShown = false;
					return;
				}
				// the peak over the run, and a level range that holds still as it animates
				size_t N = section.dist.size(), T = section.T;
				const float nan = std::numeric_limits<float>::quiet_NaN();
				sectionPeak.assign(N, nan);
				float lo = 1e30f, hi = -1e30f;
				for (size_t t = 0; t < T; t++)
					for (size_t i = 0; i < N; i++)
					{
						float g = section.groundAt(t, i), w = section.stageAt(t, i);
						if (g != g) continue;
						lo = osg::minimum(lo, g); hi = osg::maximum(hi, g);
						if (w - g > SECTION_WET && !(w <= sectionPeak[i])) sectionPeak[i] = w;
					}
				for (size_t i = 0; i < N; i++) if (sectionPeak[i] == sectionPeak[i]) hi = osg::maximum(hi, sectionPeak[i]);

				// The line along the section's own samples, at the highest the
				// surface is drawn there over the whole run (water, or ground
				// where dry): never under the surface at any timestep.  Samples
				// are where the line crosses each triangle edge, read from the
				// same vertex values the surface is drawn from, so between two
				// of them the surface is flat and the line lies on it.
				{
					std::vector<double> fx(sectionPts.size()), fy(sectionPts.size()), cum(sectionPts.size(), 0.0);
					for (size_t k = 0; k < sectionPts.size(); k++)
					{
						sww->modelToFileXY(sectionPts[k], fx[k], fy[k]);
						if (k > 0) cum[k] = cum[k - 1] + sqrt((fx[k] - fx[k-1]) * (fx[k] - fx[k-1]) + (fy[k] - fy[k-1]) * (fy[k] - fy[k-1]));
					}
					std::vector<osg::Vec3> path;
					size_t seg = 0;
					for (size_t i = 0; i < N; i++)
					{
						float top = nan;
						for (size_t t = 0; t < T; t++)
						{
							float g = section.groundAt(t, i), w = section.stageAt(t, i);
							if (g == g && !(g <= top)) top = g;
							if (w == w && !(w <= top)) top = w;
						}
						if (top != top) continue;   // off the mesh (an interior hole): join across it
						double d = section.dist[i];
						while (seg + 2 < sectionPts.size() && d > cum[seg + 1]) seg++;
						double len = cum[seg + 1] - cum[seg];
						double f = len > 0.0 ? osg::clampBetween((d - cum[seg]) / len, 0.0, 1.0) : 0.0;
						osg::Vec3 m = sww->fileXYToModel(fx[seg] + f * (fx[seg + 1] - fx[seg]), fy[seg] + f * (fy[seg + 1] - fy[seg]));
						m.z() = sww->levelToModelZ(top);
						path.push_back(m);
					}
					setHydroMarker(sectionMarker, sectionPts, lift, tick, SECTION_COLOUR, &path);
				}
				if (lo > hi) { lo = 0.0f; hi = 1.0f; }
				float pad = osg::maximum(0.05f * (hi - lo), 0.05f);
				sectionYMin = lo - pad; sectionYMax = hi + pad;
				sectionShown = true;
				showSection(ts);
				char buf[96];
				snprintf(buf, sizeof(buf), "%zu points, %.1f m (%zu triangles)", sectionPts.size(), section.length, crossed);
				g_hud->setStatus("section", buf);

				// the numbers, for copying out of the terminal
				std::cout << "# Section along";
				for (size_t k = 0; k < sectionPts.size(); k++)
				{
					double x, y;
					sww->modelToFileXY(sectionPts[k], x, y);
					std::cout << (k ? " -> (" : " (") << x << "," << y << ")";
				}
				std::cout << " in the .sww's own x/y" << std::endl;
				std::cout << "distance_m,ground_m,peak_water_m" << std::endl;
				for (size_t i = 0; i < N; i++)
				{
					float g = section.groundAt(0, i);
					if (g != g) continue;   // off the mesh
					std::cout << section.dist[i] << "," << g << ",";
					if (sectionPeak[i] == sectionPeak[i]) std::cout << sectionPeak[i];
					std::cout << std::endl;
				}
   };

   // Add a point to the hydrograph line; at the second, pull the hydrograph.
   auto addHydroPoint = [&](const osg::Vec3& linePt)
   {
				clearSection();   // one line, one graph at a time
				if (hydroPts.size() >= 2) hydroPts.clear();
				hydroPts.push_back(linePt);
				float lift, tick;
				markerSize(lift, tick);
				setHydroMarker(hydroMarker, hydroPts, lift, tick);
				if (hydroPts.size() == 1)
					g_hud->setStatus("hydrograph", "first point set, Ctrl+Alt+click the second");
				else
				{
					osg::ref_ptr<osg::FloatArray> q = new osg::FloatArray;
					size_t crossed = 0;
					if (!sww->getFlowThroughLine(hydroPts, q, crossed))
					{
						g_hud->setStatus("hydrograph", crossed ? "no velocity in this file" : "the line crosses no triangle");
						g_hud->setTimeSeriesData(new osg::FloatArray, 1.0f, "", "");
						hydroShown = false;
					}
					else
					{
						// L/s while the flow stays under 1 m3/s, as in the ANUGA GUI
						float peak = 0.0f;
						for (size_t i = 0; i < q->size(); i++) if (fabs((*q)[i]) > fabs(peak)) peak = (*q)[i];
						bool litres = fabs(peak) < 1.0f;
						osg::ref_ptr<osg::FloatArray> shown = new osg::FloatArray(*q);
						if (litres) for (size_t i = 0; i < shown->size(); i++) (*shown)[i] *= 1000.0f;
						const char* unit = litres ? "L/s" : "m3/s";
						g_hud->setTimeSeriesData(shown, sww->getTime(sww->getNumberOfTimesteps()-1),
						                         "Flow across line", unit);
						hydroShown = true;
						char buf[96];
						snprintf(buf, sizeof(buf), "peak %.3g %s (%zu triangles)", litres ? peak * 1000.0f : peak, unit, crossed);
						g_hud->setStatus("hydrograph", buf);

						// the numbers, for copying out of the terminal
						double x0, y0, x1, y1;
						sww->modelToFileXY(hydroPts[0], x0, y0);
						sww->modelToFileXY(hydroPts[1], x1, y1);
						std::cout << "# Flow across line (" << x0 << "," << y0 << ") -> (" << x1 << "," << y1
						          << ") in the .sww's own x/y; positive = left to right looking along the line" << std::endl;
						std::cout << "time_s,flow_m3_s" << std::endl;
						for (size_t i = 0; i < q->size(); i++)
							std::cout << sww->getTime(i) << "," << (*q)[i] << std::endl;
					}
				}
			   };


	// Load the initial frame so we can get grid extents.
	// loadBedslopeVertexArray auto-detects stageoffset=zmin and stageheightmax=zrange.
	sww->loadBedslopeVertexArray(0);
	bedslope->update();

	// A point given in the .sww's own x/y, sat on the ground at the nearest mesh vertex
	auto groundPoint = [&](double x, double y)
	{
		osg::Vec3 p = sww->fileXYToModel(x, y);
		osg::ref_ptr<osg::Vec3Array> bed = sww->getBedslopeVertexArray();
		float best = 1e30f;
		for (size_t i = 0; bed.valid() && i < bed->size(); i++)
		{
			float dx = (*bed)[i].x() - p.x(), dy = (*bed)[i].y() - p.y();
			if (dx*dx + dy*dy < best) { best = dx*dx + dy*dy; p.z() = (*bed)[i].z(); }
		}
		return p;
	};

	// -hydroline: the hydrograph line given in the .sww's own x/y, as if Ctrl+Alt+clicked
	if (!hydrolinestr.empty())
	{
		double hx0, hy0, hx1, hy1;
		if (sscanf(hydrolinestr.c_str(), "%lf,%lf,%lf,%lf", &hx0, &hy0, &hx1, &hy1) == 4)
		{
			addHydroPoint(groundPoint(hx0, hy0));
			addHydroPoint(groundPoint(hx1, hy1));
		}
		else
			osg::notify(osg::WARN) << "Invalid -hydroline \"" << hydrolinestr << "\" (expected x0,y0,x1,y1)" << std::endl;
	}

	// -sectionline: the section line given in the .sww's own x/y, as if Ctrl+Shift+clicked
	if (!sectionlinestr.empty())
	{
		std::vector<double> v;
		std::stringstream ss(sectionlinestr);
		std::string item;
		bool good = true;
		while (std::getline(ss, item, ','))
		{
			char* end = NULL;
			double d = strtod(item.c_str(), &end);
			if (end == item.c_str()) { good = false; break; }
			v.push_back(d);
		}
		if (good && v.size() >= 4 && v.size() % 2 == 0)
			for (size_t k = 0; k + 1 < v.size(); k += 2) addSectionPoint(groundPoint(v[k], v[k + 1]), 0);
		else
			osg::notify(osg::WARN) << "Invalid -sectionline \"" << sectionlinestr << "\" (expected x0,y0,x1,y1[,x2,y2...])" << std::endl;
	}

	// Scan a sample of timesteps to set the CM_STAGE colour range from actual
	// wet-cell stage values rather than the full terrain elevation range.
	if (!hasStageMin)
	{
		float minWet, maxWet;
		sww->getWetStageRange(minWet, maxWet);
		applyNiceStageRange(sww, minWet, maxWet);
	}

	// Auto-set nice initial maxima for positive quantities from per-vertex data.
	if (sww->hasMaxima())
	{
		if (!hasHmax) {
			float m = sww->getActualMaxDepth();
			if (m > 0) sww->setHeightMax(niceUp(m));
		}
		if (!hasSpeedMax) {
			float m = sww->getActualMaxSpeed();
			if (m > 0) sww->setSpeedMax(niceUp(m));
		}
		if (!hasMomMax) {
			float m = sww->getActualMaxMomentum();
			if (m > 0) sww->setMomentumMax(niceUp(m));
		}
	}

	// Apply explicit command-line overrides last.
	if (hasHmax)     sww->setHeightMax(userHmax);
	if (hasStageMin) sww->setStageOffset(userStageMin);

	// Authoritative stage range — owned here in main so that loadBedslopeVertexArray
	// (called on texture-mode switches and animated bedslopesl) cannot silently clobber
	// values the user has adjusted.  Re-synced to sww at the top of every frame.
	float stageLo = sww->getStageOffset();
	float stageHi = stageLo + sww->getStageHeightMax();

	osg::Switch * grid_switch = new osg::Switch();
	grid_switch->addChild(Axes_Create(bedslope->getBound()));
	grid_switch->setAllChildrenOff();
	model->addChild(grid_switch);

   // allow vertical scaling from command line parameter
   model->setScale( osg::Vec3(1.0, 1.0, vscale) );
   // GL_NORMALIZE renormalizes normals after the inverse-transpose of the scale transform
   model->getOrCreateStateSet()->setMode(GL_NORMALIZE, osg::StateAttribute::ON);

	// Allow us to switch the sky on and off if we don't want photo-realism
	osg::Switch * sky_switch = new osg::Switch();	

	if( !arguments.read("-nosky") )
	{
		std::string sky_tex_path = sww->getSwollenDir() + std::string("/images/sky_small.jpg");
		std::cout << "sky texture path: " << sky_tex_path << std::endl;
		
		// surrounding sky sphere
		sky_switch->addChild(Skybox_Create(10.0, sky_tex_path ));
		sky_switch->setAllChildrenOn();
		rootnode->addChild(sky_switch);
	}

	// -transparent starts with the sky off and a zero-alpha clear colour.
	applyBackground( viewer, sky_switch, transparent_bg );

   // add model to viewer.
   viewer.setSceneData(rootnode);
 
   // any option left unread are converted into errors to write out later.
   arguments.reportRemainingOptionsAsUnrecognized();
 
   // report any errors if they have occured when parsing the program aguments.
   if (arguments.errors())
   {
	  arguments.writeErrorMessages(std::cout);
	  return 1;
   }

	// set up the camera manipulators.

	//osgGA::MatrixManipulator * mman = new osgGA::FlightManipulator();
	TerrainManipulatorNoHomeOnResize * mman = new TerrainManipulatorNoHomeOnResize();
	mman->setNode(model);
	mman->setAutoComputeHomePosition( false );
	mman->setHomePosition(
	  osg::Vec3d(-0.1,-3,3),  // camera location (slight left offset so scene clears HUD column)
	  osg::Vec3d(-0.1,0,0),   // camera target
	  osg::Vec3d(0,1,1) );    // camera up vector
	mman->setMinimumDistance(0.000001);
	viewer.setCameraManipulator(mman);
	viewer.home();

	// add the state manipulator
	osgGA::StateSetManipulator * ssm = new osgGA::StateSetManipulator(viewer.getCamera()->getOrCreateStateSet());
	ssm->setKeyEventToggleBackfaceCulling('b');
	ssm->setKeyEventToggleLighting('l');
	ssm->setKeyEventToggleTexturing('\0');  // handled by KeyboardEventHandler
	ssm->setKeyEventCyclePolygonMode('\0');
	viewer.addEventHandler( ssm );

	// register additional event handler
	KeyboardEventHandler* event_handler = new KeyboardEventHandler(sww->getNumberOfTimesteps(), tps);
	viewer.addEventHandler(event_handler);

	// Help panel is built into the HUD; no separate OSG HelpHandler needed.

	// add the window size toggle handler (provides fullscreen toggle on 'f')
	viewer.addEventHandler(new osgViewer::WindowSizeHandler);

	// add the stats handler
	viewer.addEventHandler(new osgViewer::StatsHandler);

	// create the windows and run the threads.
	// setUpViewInWindow starts in a decorated window so the WM applies borders
	// immediately.  setUpViewOnSingleScreen fills the whole screen at the X11
	// level, which some WMs don't decorate until the user toggles fullscreen.
	// The user can still press 'f' to go fullscreen on screen 0.
	{
		// Measure the screen named by $DISPLAY.  ScreenIdentifier(0) on its own
		// means display :0, which under a virtual X server (Xvfb on :99, say) is
		// a different X server, or none at all on a headless node.
		osg::GraphicsContext::ScreenIdentifier si;
		si.readDISPLAY();
		si.setUndefinedScreenDetailsToDefaultScreen();

		unsigned int sw = 1024, sh = 768;
		osg::GraphicsContext::WindowingSystemInterface* wsi =
			osg::GraphicsContext::getWindowingSystemInterface();
		if (wsi)
			wsi->getScreenResolution(si, sw, sh);
		unsigned int w = sw * 3 / 4, h = sh * 3 / 4;
		if (winW > 0)
		{
			w = winW;
			h = winH;
			if (w > sw || h > sh)
				std::cout << "Warning: -window " << w << "x" << h << " is larger than the "
				          << sw << "x" << sh << " screen" << std::endl;
		}
		int x = w < sw ? (sw - w) / 2 : 0;
		int y = h < sh ? (sh - h) / 2 : 0;
		viewer.setUpViewInWindow(x, y, w, h, si.screenNum);
	}
	// Single-threaded: draw happens on the main thread in sync with the geometry
	// update.  Multi-threaded mode causes the draw thread to read vertex arrays
	// while the main thread is writing them (different timestep), producing the
	// "jumping between timeslices" flicker seen in fullscreen on Windows.
	viewer.setThreadingModel(osgViewer::Viewer::SingleThreaded);
	viewer.realize();

	unsigned int timestep = 0;
	unsigned int flowTimestep = 0;   // the timestep the water shows this frame

	while( !viewer.done() )
	{
		// Re-apply authoritative stage range before any geometry update so that
		// loadBedslopeVertexArray (animated bedslope / texture switch) cannot corrupt it.
		sww->setStageOffset(stageLo);
		sww->setStageHeightMax(stageHi - stageLo);

		if( !playbackmode )
		{
			 // current time in seconds
			 double time = viewer.getFrameStamp()->getReferenceTime();

			 event_handler->setTime( time );
			 timestep = event_handler->getTimestep();
			 water->setTimeStep(timestep);
			 flowTimestep = timestep;
			 bedslope->setTimeStep(timestep);
			 g_hud->setTime( sww->getTime(timestep) );

			// these methods do their own dirty checking
			water->setWireframe((event_handler->getWireframeMode() & WF_WATER) > 0);
			bedslope->setWireframe((event_handler->getWireframeMode() & WF_BED) > 0);

			if( event_handler->toggleCulling() )
			{
				bool culling = water->getCulling();
				water->setCulling(!culling);
				g_hud->setStatus("culling", culling ? "on" : "off");
			}

			GridMode ge = event_handler->getGridMode();
			viewer.setGrid(grid_switch, ge);

			static ColorMode colorMode_last = CM_BLUE;
			ColorMode colorMode = event_handler->getColorMode();
			bool colorChanged = (colorMode != colorMode_last);
			colorMode_last = colorMode;
			sww->setColorMode(colorMode);
			if (colorChanged)
			{
				water->setEnvMapEnabled(colorMode == CM_BLUE);
				water->forceRefresh();
			}

			// [/] moves right endpoint; {/} moves left endpoint (stage only); ,/. pans range (stage only)
			int nudge    = event_handler->scaleNudge();
			int minNudge = event_handler->minNudge();
			if (nudge != 0 || minNudge != 0 || colorChanged)
			{
				char buf[64];
				if (colorMode == CM_BLUE)
				{
					snprintf(buf, sizeof(buf), "blue");
				}
				else if (colorMode == CM_SPEED || colorMode == CM_MAX_SPEED)
				{
					if (nudge != 0)
					{
						float newMax = (nudge > 0) ? niceNext(sww->getSpeedMax())
						                           : nicePrev(sww->getSpeedMax());
						sww->setSpeedMax(newMax);
					}
					else if (colorChanged)
						sww->setSpeedMax(niceUp(sww->getSpeedMax()));
					const char* label = (colorMode == CM_MAX_SPEED) ? "max speed" : "speed";
					snprintf(buf, sizeof(buf), "%s [0, %g m/s]", label, sww->getSpeedMax());
				}
				else if (colorMode == CM_MOMENTUM || colorMode == CM_MAX_MOMENTUM)
				{
					if (nudge != 0)
					{
						float newMax = (nudge > 0) ? niceNext(sww->getMomentumMax())
						                           : nicePrev(sww->getMomentumMax());
						sww->setMomentumMax(newMax);
					}
					else if (colorChanged)
						sww->setMomentumMax(niceUp(sww->getMomentumMax()));
					const char* label = (colorMode == CM_MAX_MOMENTUM) ? "max momentum" : "momentum";
					snprintf(buf, sizeof(buf), "%s [0, %g m^2/s]", label, sww->getMomentumMax());
				}
				else if (colorMode == CM_STAGE || colorMode == CM_MAX_STAGE)
				{
					float lo   = stageLo;
					float hi   = stageHi;
					float step = niceStep(hi - lo);
					if (colorChanged && nudge == 0 && minNudge == 0)
					{
						lo = snapToStep(lo, step);
						hi = snapToStep(hi, step);
						if (hi <= lo) hi = lo + step;
					}
					if (nudge != 0)
					{
						float newHi = snapToStep(hi + step * nudge, step);
						if (newHi <= lo + step * 0.5f) newHi = lo + step;
						hi = newHi;
					}
					if (minNudge != 0)
					{
						float newLo = snapToStep(lo + step * minNudge, step);
						if (lo < 0.0f && newLo > 0.0f) newLo = 0.0f;
						if (lo > 0.0f && newLo < 0.0f) newLo = 0.0f;
						if (newLo >= hi - step * 0.5f)  newLo = hi - step;
						lo = newLo;
					}
					stageLo = lo;
					stageHi = hi;
					sww->setStageOffset(lo);
					sww->setStageHeightMax(hi - lo);
					const char* label = (colorMode == CM_MAX_STAGE) ? "max stage" : "stage";
					snprintf(buf, sizeof(buf), "%s [%g, %g] m", label, lo, hi);
				}
				else
				{
					// depth / max depth: [0, max]
					if (nudge != 0)
					{
						float newMax = (nudge > 0) ? niceNext(sww->getHeightMax())
						                           : nicePrev(sww->getHeightMax());
						sww->setHeightMax(newMax);
					}
					else if (colorChanged)
						sww->setHeightMax(niceUp(sww->getHeightMax()));
					const char* label = (colorMode == CM_MAX_DEPTH) ? "max depth" : "depth";
					snprintf(buf, sizeof(buf), "%s [0, %g m]", label, sww->getHeightMax());
				}
				if (nudge != 0 || minNudge != 0) water->forceRefresh();
				g_hud->setStatus("color", std::string(buf));
			}

			int rangeNudge = event_handler->rangeNudge();
			if (rangeNudge != 0 && (colorMode == CM_STAGE || colorMode == CM_MAX_STAGE))
			{
				float step   = niceStep(stageHi - stageLo);
				float newOff = snapToStep(stageLo + step * rangeNudge, step);
				float width  = stageHi - stageLo;
				stageLo = newOff;
				stageHi = newOff + width;
				sww->setStageOffset(stageLo);
				sww->setStageHeightMax(stageHi - stageLo);
				water->forceRefresh();
				char buf[64];
				const char* label = (colorMode == CM_MAX_STAGE) ? "max stage" : "stage";
				snprintf(buf, sizeof(buf), "%s [%g, %g] m", label, stageLo, stageHi);
				g_hud->setStatus("color", std::string(buf));
			}

			updateColorBar(sww);

			int zNudge = event_handler->zScaleNudge();
			if (zNudge != 0)
			{
				vscale *= (zNudge > 0) ? 1.5f : (1.0f / 1.5f);
				if (vscale < 0.01f) vscale = 0.01f;
				model->setScale(osg::Vec3(1.0, 1.0, vscale));
				sww->setVScale(vscale);
				water->forceRefresh();
				bedslope->forceRefresh();
				char buf[32];
				snprintf(buf, sizeof(buf), "%.2fx", vscale);
				g_hud->setStatus("vscale", std::string(buf));
			}

			int wdNudge = event_handler->wetDepthNudge();
			if (wdNudge != 0)
			{
				float wd = sww->getWetDepth();
				if (wdNudge > 0)
					wd = (wd <= 0.0f) ? kWetDepthLadder[0] : wetDepthNext(wd);
				else
					wd = wetDepthPrev(wd);
				sww->setWetDepth(wd);
				water->forceRefresh();
				char buf[48];
				if (wd <= 0.0f)
					snprintf(buf, sizeof(buf), "off");
				else
					snprintf(buf, sizeof(buf), "0-%.3g m", wd);
				g_hud->setStatus("wetdepth", std::string(buf));
			}

			{
				int panX = event_handler->getPanX();
				int panY = event_handler->getPanY();
				if (panX != 0 || panY != 0)
				{
					osgGA::CameraManipulator* manip = viewer.getCameraManipulator();
					osg::Matrixd m = manip->getMatrix();
					// Extract right and up vectors from camera matrix (column 0 and 1)
					osg::Vec3d right(m(0,0), m(0,1), m(0,2));
					osg::Vec3d up(m(1,0), m(1,1), m(1,2));
					// Pan step: 3% of eye distance from origin
					osg::Vec3d eye(m(3,0), m(3,1), m(3,2));
					double step = eye.length() * 0.03;
					osg::Vec3d delta = right * (-panX * step) + up * (-panY * step);
					m(3,0) += delta.x();
					m(3,1) += delta.y();
					m(3,2) += delta.z();
					manip->setByMatrix(m);
				}
			}

			if (event_handler->toggleTexture())
			{
				if (texModes.size() > 1)
				{
					// Cycle bedslope texture: colour -> osm -> satellite -> colour ...
					texMode = (texMode + 1) % (int)texModes.size();
					bedslope->setTextureImage(texModes[texMode].img.get());
					g_hud->setStatus("mode", texModes[texMode].label);
				}
			}

			if (event_handler->toggleCentroid() && sww->hasCentroidData())
			{
				SWWReader::DataMode dm = sww->getDataMode();
				dm = (SWWReader::DataMode)((dm + 1) % SWWReader::DM_NUM_OF);
				if (dm == SWWReader::DM_CENTROID_FACETED)
				{
					const unsigned long long avail = SWWReader::availableMemoryBytes();
					if (avail > 0 && sww->facetedExtraBytes() > avail)
					{
						std::cout << "Skipping faceted mode: not enough memory for this mesh." << std::endl;
						dm = (SWWReader::DataMode)((dm + 1) % SWWReader::DM_NUM_OF);
					}
				}
				sww->setDataMode(dm);
				water->forceRefresh();
				const char* labels[] = {"vertex", "centroid", "faceted"};
				g_hud->setStatus("data", labels[dm]);
			}

			if (event_handler->checkToggleHelp())
				g_hud->toggleHelp();

			if (event_handler->checkCycleFlow())
				flow->cycleMode();
			flow->nudgeSpacing(event_handler->flowDensityNudge());

			bool mouseClicked = event_handler->checkMouseClicked();
			if (mouseClicked)
			{
				// a plain or Shift click removes a hydrograph or section line
				clearHydro();
				clearSection();
			}

			osg::Vec3 linePt;
			if (event_handler->checkLinePoint(linePt))
				addHydroPoint(linePt);
			if (event_handler->checkSectionPoint(linePt))
				addSectionPoint(linePt, flowTimestep);

			if (mouseClicked || (colorChanged && !hydroShown && !sectionShown))
			{
				int sp = event_handler->getSelectedPoly();

				// Map colour mode to timeseries quantity
				SWWReader::TimeSeriesType tsType;
				std::string tsTitle, tsUnit;
				switch (colorMode)
				{
					case CM_BLUE: case CM_DEPTH: case CM_MAX_DEPTH:
						tsType = SWWReader::TSTYPE_DEPTH;
						tsTitle = "Depth"; tsUnit = "m"; break;
					case CM_SPEED: case CM_MAX_SPEED:
						tsType = SWWReader::TSTYPE_SPEED;
						tsTitle = "Speed"; tsUnit = "m/s"; break;
					case CM_MOMENTUM: case CM_MAX_MOMENTUM:
						tsType = SWWReader::TSTYPE_MOMENTUM_MAGNITUDE;
						tsTitle = "Momentum"; tsUnit = "m^2/s"; break;
					default: // CM_STAGE, CM_MAX_STAGE
						tsType = SWWReader::TSTYPE_STAGE;
						tsTitle = "Stage"; tsUnit = "m"; break;
				}

				osg::ref_ptr<osg::FloatArray> time_series = new osg::FloatArray;
				if (sp >= 0)
					sww->getTimeSeries(sp, tsType, time_series);

				g_hud->setTimeSeriesData(time_series, sww->getTime(sww->getNumberOfTimesteps()-1), tsTitle, tsUnit);
			}
			

			if( event_handler->checkReturnOrigin() )
			{
				viewer.getCameraManipulator()->home(0.0);
			}
		

			// '1' key starts/stops recording of view/position/setting info
			if( event_handler->toggleRecording() )
			{
				switch( recordingmode )
				{
				   case false : 
					  recordingmode = true; 		  
					  g_hud->setStatus("recorder", "recording");
					  break;
				   case true : 
					  recordingmode = false; 
					  g_hud->setStatus("recorder", "paused");
					  break;
				}
			}


			// '2' key starts playback of recorded frames
			if( event_handler->togglePlayback() && statelist.size() > 0 )
			{
				recordingmode = false;
				playbackmode = true; 
				g_hud->setStatus("recorder", "playback");
				event_handler->setPaused( true );
				playback_index = 0;
			}

			if( recordingmode )
			{
				State state = State();
				state.setTimestep( event_handler->getTimestep() );
				state.setCulling( sww->getCulling() );
				state.setWireframe( event_handler->getWireframeMode() );
				state.setGrid( event_handler->getGridMode() );
				state.setShowHUD( g_hud->isVisible());
				state.setShowTexture(ssm->getTextureEnabled());
				state.setLighting(ssm->getLightingEnabled());
				state.setTexMode(texMode);
				state.setFlowMode((int)flow->getMode());
				state.setFlowSpacing(flow->getSpacing());
				state.setMatrix(viewer.getCameraManipulator()->getMatrix());
				statelist.push_back( state );
			}
		}
		else
		{
			// in playback mode
			State state = statelist.at( playback_index );
			water->setTimeStep( state.getTimestep() );
			flowTimestep = state.getTimestep();
			bedslope->setTimeStep( state.getTimestep() );
			water->setWireframe((state.getWireframe() & WF_WATER) > 0);
			bedslope->setWireframe((state.getWireframe() & WF_BED) > 0);
			water->setCulling( state.getCulling() );
			viewer.setGrid(grid_switch, state.getGrid());
			ssm->setTextureEnabled(state.getShowTexture());
			ssm->setLightingEnabled(state.getLighting());
			// imagery and the velocity overlay as recorded (an older macro
			// without them leaves them as the command line set them)
			if (state.getTexMode() >= 0 && state.getTexMode() < (int)texModes.size() &&
			    state.getTexMode() != texMode)
			{
				texMode = state.getTexMode();
				bedslope->setTextureImage(texModes[texMode].img.get());
			}
			if (state.getFlowMode() >= 0 && state.getFlowMode() < FlowOverlay::FLOW_NUM_OF &&
			    state.getFlowMode() != (int)flow->getMode())
				flow->setMode((FlowOverlay::Mode)state.getFlowMode());
			if (state.getFlowSpacing() > 0.0f) flow->setSpacing(state.getFlowSpacing());

			// update HUD
			g_hud->setTime( sww->getTime(state.getTimestep()) );
			g_hud->setVisible(state.getShowHUD());
			g_hud->setStatus("culling", state.getCulling() ? "on" : "off");
			g_hud->setWireframe((WireframeMode)state.getWireframe());
			g_hud->setStatus("mode", texModes[texMode].label);
			updateColorBar(sww);

			// loop playback
			playback_index ++;
			if( playback_index == statelist.size() )
			{
				if( loop )
				{
					playback_index = 0;
				}
				else
				{
					viewer.setDone(true);
				}
			}

			// '2' key stops playback of recorded frames
			if( event_handler->togglePlayback() )
			{
				playbackmode = false; 
				g_hud->setStatus("recorder", "paused");
				event_handler->setPaused( true );
			}

			viewer.getCameraManipulator()->setByMatrix(state.getMatrix());
	  }


	  // '3' key causes compiled animation to be saved to disk
	  if( event_handler->toggleSave() )
	  {
		 std::fstream f;
		 f.open( "movie.swm", std::fstream::out );
		 if( f.is_open() )
		 {
			f << "# SWM 1.0 START" << std::endl;
			arguments.write( f );
			statelist.write( f );
			f << "# SWM END" << std::endl;
			f.close();
		 }
		 std::cout << "Wrote macro file movie.swm" << std::endl;

		g_hud->setStatus("filename", "saved as movie.swm");

	  }

		if (savemovie)
		{
			cap_handler->captureNextFrame(viewer);
		}

		// 'B' toggles the transparent background.  The capture format follows
		// it, because alpha only survives in PNG.
		if( event_handler->toggleTransparent() )
		{
			transparent_bg = !transparent_bg;
			applyBackground( viewer, sky_switch, transparent_bg );
			capture_op->setTransparent( transparent_bg );
			g_hud->setStatus("background", transparent_bg ? "transparent (.png)" : "sky (.jpg)");
		}

		// Toggle sky and update bed texture if we have toggled texturing
		bool tex_enabled = ssm->getTextureEnabled();
		static bool tex_enabled_last = tex_enabled;
		if (tex_enabled != tex_enabled_last)
		{
			if (tex_enabled)
			{
				// Not while the background is transparent: the sky would come
				// back on underneath it and the alpha would be for nothing.
				if (!transparent_bg) sky_switch->setAllChildrenOn();
				bedslope->onRefreshTextured(true);
			}
			else
			{
				sky_switch->setAllChildrenOff();
				bedslope->onRefreshTextured(false);
			}
		}
		tex_enabled_last = tex_enabled;

		// scene-graph updates
		water->update();
		bedslope->update();
		// The camera, for the overlay's screen-pixel spacing: the point being
		// looked at (where the line of sight meets the model's mid height) and
		// model units per pixel there.  The model transform only scales z, so
		// world x/y are model x/y.
		{
			osg::Camera* cam = viewer.getCamera();
			const osg::Viewport* vp = cam->getViewport();
			double fovy, aspect, zn, zf;
			if (vp && vp->height() > 0 && cam->getProjectionMatrixAsPerspective(fovy, aspect, zn, zf))
			{
				osg::Matrixd inv = osg::Matrixd::inverse(cam->getViewMatrix());
				osg::Vec3d eye = inv.getTrans();
				osg::Vec3d dir(-inv(2,0), -inv(2,1), -inv(2,2));
				dir.normalize();
				const osg::BoundingSphere& bs = bedslope->get()->getBound();
				double zw = bs.center().z() * vscale;
				osg::Vec3d focus;
				// the ground the line of sight meets (the model only scales z,
				// so intersect the bed in its own coordinates)
				osg::Vec3d farPt = eye + dir * (4.0 * (bs.radius() * osg::maximum(1.0, (double)vscale) + (eye - bs.center()).length()));
				osg::ref_ptr<osgUtil::LineSegmentIntersector> hit = new osgUtil::LineSegmentIntersector(
					osg::Vec3d(eye.x(), eye.y(), eye.z() / vscale), osg::Vec3d(farPt.x(), farPt.y(), farPt.z() / vscale));
				osgUtil::IntersectionVisitor hiv(hit.get());
				bedslope->get()->accept(hiv);
				if (hit->containsIntersections())
				{
					osg::Vec3d p = hit->getFirstIntersection().getWorldIntersectPoint();
					focus = osg::Vec3d(p.x(), p.y(), p.z() * vscale);
				}
				else if (dir.z() < -1e-3 && eye.z() > zw)
					focus = eye + dir * ((zw - eye.z()) / dir.z());
				else   // looking level or up: the point as far along as the model's middle
					focus = eye + dir * (osg::Vec3d(bs.center().x(), bs.center().y(), zw) - eye).length();
				double upp = 2.0 * (focus - eye).length() * tan(osg::DegreesToRadians(fovy) / 2.0) / vp->height();
				// cover the window with a margin for panning and tilted views
				double half = 0.8 * upp * osg::maximum(vp->width(), vp->height());
				flow->setView((float)focus.x(), (float)focus.y(), (float)upp, (float)half);
			}
		}
		// after the water: it reads the timestep the water surface just loaded
		flow->update(flowTimestep);
		if (sectionShown && flowTimestep != sectionStep)
			showSection(flowTimestep);   // the water moves with the animation
		g_hud->setStatus("flow", flow->statusText());
		g_hud->update();

		// fire off the cull and draw traversals of the scene.
		viewer.frame();

		// Cap frame rate to limit X11 display bandwidth (default 30fps).
		{
			static osg::Timer_t prevTick = osg::Timer::instance()->tick();
			double minFrame = 1.0 / maxFps;
			osg::Timer_t now = osg::Timer::instance()->tick();
			double elapsed = osg::Timer::instance()->delta_s(prevTick, now);
			if (elapsed < minFrame)
				OpenThreads::Thread::microSleep(
					(unsigned int)((minFrame - elapsed) * 1e6));
			prevTick = osg::Timer::instance()->tick();
		}
	}

#ifdef _WIN32
	// TerminateProcess kills the process immediately without calling DLL detach
	// handlers or static destructors.  ExitProcess and exit() both trigger DLL
	// teardown, which hangs in the MinGW/OSG runtime on Windows.  We only read
	// SWW files so abandoning open handles is safe.
	TerminateProcess(GetCurrentProcess(), 0);
#else
	return 0;
#endif
}
