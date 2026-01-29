
#include "cvglAnalysisData.hpp"

using namespace std;

MapOSC AnalysisData::getOSC() const
{
    MapOSC osc;

    // osc.addMessage("/id_idx", id_idx);
    // osc.addMessage("/start_time", start_time);

    // aspect
    osc.addMessage("/ids", id);
    osc.addMessage("/center/x", center_x);
    osc.addMessage("/center/y", center_y);
    osc.addMessage("/size/x", size_x);
    osc.addMessage("/size/y", size_y);
    osc.addMessage("/centroid/x", centroid_x);
    osc.addMessage("/centroid/y", centroid_y);
    osc.addMessage("/eccentricity", eccentricity);
    osc.addMessage("/rotrect/major", rotrect_major);
    osc.addMessage("/rotrect/minor", rotrect_minor);
    osc.addMessage("/angle", angle);
    osc.addMessage("/area", contour_area);
    osc.addMessage("/hull/area", hull_area);
    osc.addMessage("/parimeter", parimeter);
    osc.addMessage("/isconvex", convex);
    osc.addMessage("/parent", parent);

// dim_xy
    osc.addMessage("/defect/count", defect_count);
    osc.addMessage("/defect/dist_sum", defect_dist_sum);
    osc.addMessage("/hull/count", hull_count);
// contour count
    osc.addMessage("/count", ncontours);


    osc.addMessage("/focus", focus);


    osc.addMessage("/elongation", elongation);
    osc.addMessage("/verticality", verticality);
    osc.addMessage("/centroid/dist", centroid_dist);
    osc.addMessage("/centroid/angle", centroid_angle);


    osc.addMessage("/defect/rel/mean/angle", defect_rel_mean_angle);
    osc.addMessage("/defect/rel/depthweight", defect_rel_depthweight);

    osc.addMessage("/elapsed/contour", elapsed_contour);
    osc.addMessage("/start/centroid/x", start_centroid_x);
    osc.addMessage("/start/centroid/y", start_centroid_y);

    osc.addMessage("/delta/centroid/x", delta_centroid_x);
    osc.addMessage("/delta/centroid/y", delta_centroid_y);
    osc.addMessage("/delta/centroid/dist", delta_centroid_dist);
    osc.addMessage("/moved", delta_centroid_dist);

    osc.addMessage("/noteOn/idx", noteOn_idx);
    osc.addMessage("/sustain/prev/idx", sustain_idx);
    osc.addMessage("/noteOff/prev/idx", noteOff_prev_idx);


    std::vector<int> idx(ncontours);
    for(size_t i=0; i<ncontours; ++i) idx[i] = (int)i;
    osc.addMessage("/idx", idx);

    // Dynamic Layer Stats
    for(size_t k = 0; k < layer_names.size(); ++k) {
        std::string name = layer_names[k];
        
        std::vector<double> means(ncontours);
        std::vector<double> vars(ncontours);
        // std::vector<double> mins(ncontours);
        std::vector<double> maxs(ncontours);
        std::vector<double> stds(ncontours);
        
        for(size_t i = 0; i < ncontours; ++i) {
            if(k < pix_channel_stats[i].size()) {
                const auto& s = pix_channel_stats[i][k];
                means[i] = s.mean;
                vars[i] = s.variance;
                maxs[i] = s.max;
                stds[i] = std::sqrt(s.variance);
            } else {
                means[i] = 0;
                vars[i] = 0;
                maxs[i] = 0;
                stds[i] = 0;
            }
        }
        
        osc.addMessage("/pix/" + name + "/mean", means);
        osc.addMessage("/pix/" + name + "/var", vars);
        osc.addMessage("/pix/" + name + "/max", maxs);
        osc.addMessage("/pix/" + name + "/std", stds);
    }


    return osc;
}
