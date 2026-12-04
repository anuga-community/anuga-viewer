#ifndef LINEGRAPH_H_
#define LINEGRAPH_H_

#include <vector>
#include <string>
#include <osg/Geode>
#include <osg/Geometry>
#include <osg/Array>
#include <osg/BoundingBox>

/**
 * Class to show a line graph of a 1D array.
 */
class LineGraph
{
public:
	LineGraph();

	/**
	 * Setup the linegraph geometry description
     * @aMinY the minimum Y value on the graph - this will be subtracted from
     *        all data
	 */
	osg::Geode * setUpScene(const std::string & aLabel, const std::string & aUnit, const osg::FloatArray * aData, float aTimeLength, const osg::Vec3 & aPos, const osg::Vec2 & aSize);

	/** One line of a profile graph; NaN values leave a gap. */
	struct Series
	{
		std::string name;
		std::vector<float> y;
		osg::Vec4 colour;
		float width;
		bool dashed;
	};

	/**
	 * A profile: several series against distance along a line (x, metres),
	 * on a fixed y range so the graph does not jump as it animates.  The
	 * area between series aFillTop and aFillBase (indices, -1 for none) is
	 * shaded where both have values and the top is higher.
	 */
	osg::Geode * setUpProfile(const std::string & aLabel, const std::vector<float> & aX,
	                          const std::vector<Series> & aSeries, float aYMin, float aYMax,
	                          int aFillTop, int aFillBase, const osg::Vec3 & aPos, const osg::Vec2 & aSize);

	/**
	 * Get the linegraph's geode
	 */
	osg::Geode * getGeode()	{	return _geode;	}

protected:

	osg::Geometry* createBackgroundRectangle(const osg::Vec3& pos, const float width, const float height, osg::Vec4& color);
	osg::Geometry* createGraphGrid(const osg::Vec3& pos, const float width, const float height, osg::Vec4& color, int numHLines);
    
    /**
     *  Create the actual graphed data.
     */
	osg::Geometry* createGraphGeometry(const osg::Vec3& pos, float width, float height, const osg::Vec4& colour, const osg::FloatArray * aData);

protected:
	osg::Geode * _geode;
};

/**
 * Create axes
 */
osg::Node * Axes_Create(const osg::BoundingBox & aBB);

osg::Geometry* IntensityBar_Create(const osg::Vec3& pos, const float width, const float height);

#endif	// LINEGRAPH_H_
