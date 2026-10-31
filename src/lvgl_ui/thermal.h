#ifndef THERMAL_H
#define THERMAL_H

/* Aggregated SoC temperatures, in milli-degrees C (-1 when unavailable).
 * battery: the "battery" zone; cpu: max of the cpu and cpuss zones;
 * gpu: max of the gpuss zones. */
struct thermal {
    int battery, cpu, gpu;
};

void thermal_read(struct thermal *t);

#endif
