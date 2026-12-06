#include "solver/CudaBackend.h"
#include <cuda_runtime.h>
#include <curand_kernel.h>
#include <stdexcept>

namespace bm_cuda {
    static void check(cudaError_t e) {
        if (e != cudaSuccess) throw std::runtime_error(cudaGetErrorString(e));
    }

    std::string device() {
        int count = 0, id = 0;
        check(cudaGetDeviceCount(&count));
        if (!count) throw std::runtime_error("No CUDA device found");
        check(cudaGetDevice(&id));
        cudaDeviceProp p{};
        check(cudaGetDeviceProperties(&p, id));
        check(cudaFree(nullptr));
        return p.name;
    }

    using Random = curandStatePhilox4_32_10_t;

    template<class T>
    struct Buffer {
        T *p = nullptr;
        ~Buffer() { if (p) cudaFree(p); }
        void allocate(std::size_t n) { if (n) check(cudaMalloc(reinterpret_cast<void **>(&p), n * sizeof(T))); }

        void upload(const T *src, std::size_t n) {
            if (n) check(cudaMemcpy(p, src, n * sizeof(T), cudaMemcpyHostToDevice));
        }
    };

    struct Context {
        Config c;
        std::size_t n, ns;
        Buffer<Particle> particles;
        Buffer<Random> rng, mod;
        Buffer<Segment> segments;
        Buffer<double> samples, factors;
        Buffer<int> invalid;
    };

    void Destroy::operator()(Context *p) const noexcept { delete p; }

    __global__ void seed_rng(Random *rng, Random *mod, Particle *p, Config c, std::size_t n, unsigned long long seed) {
        auto i = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;
        if (i < n) {
            curand_init(seed, i, 0, rng + i);
            if (c.stochastic) {
                curand_init(seed, i + n, 0, mod + i);
                p[i].in_a = 1.0 - curand_uniform_double(mod + i) < c.stationary;
            }
        }
    }

    Handle create(Config c, const Segment *segments, std::size_t ns, const double *samples,
                  std::size_t nm, const Particle *particles, std::size_t n, unsigned long long seed) {
        Handle h(new Context{});
        h->c = c;
        h->n = n;
        h->ns = ns;
        h->particles.allocate(n);
        h->particles.upload(particles, n);
        h->segments.allocate(ns);
        h->segments.upload(segments, ns);
        h->samples.allocate(nm);
        h->samples.upload(samples, nm);
        h->rng.allocate(n);
        h->factors.allocate(1024);
        h->invalid.allocate(1);
        if (c.stochastic) h->mod.allocate(n);
        seed_rng<<<(n - 1) / 256 + 1,256>>>(h->rng.p, h->mod.p, h->particles.p, c, n, seed);
        check(cudaGetLastError());
        return h;
    }

    __device__ float force(Config c, const Segment *seg, std::size_t ns, const double *y, double x, double g) {
        x = c.period == 1.0 ? x - floor(x) : x - c.period * floor(x / c.period);
        if (!ns) {
            constexpr float tau = 6.2831853071795864769f;
            const float a = cosf(tau * static_cast<float>(x));
            return -static_cast<float>(g) * (tau * static_cast<float>(c.v1) * a
                                             + 2.f * tau * static_cast<float>(c.v2) * (2.f * a * a - 1.f));
        }
        std::size_t lo = 0, hi = ns;
        while (hi - lo > 1) {
            auto mid = lo + (hi - lo) / 2;
            if (x < seg[mid].left) hi = mid;
            else lo = mid;
        }
        auto row = seg[lo];
        const auto *a = y + row.offset;
        if (row.constant) return -static_cast<float>(g) * static_cast<float>(a[0]);
        double u = (x - row.left) * row.inv;
        if (u <= 0) return -static_cast<float>(g) * static_cast<float>(a[0]);
        if (u >= row.intervals) return -static_cast<float>(g) * static_cast<float>(a[c.piecewise ? row.intervals : 0]);
        auto i = static_cast<std::size_t>(u);
        const float t = static_cast<float>(u - i);
        const float left = static_cast<float>(a[i]);
        const float right = static_cast<float>(a[i + 1]);
        return -static_cast<float>(g) * ((1.f - t) * left + t * right);
    }

    __global__ void evolve(Config c, const Segment *seg, std::size_t ns, const double *y,
                           Particle *p, Random *rng, Random *mod, std::size_t n, const double *factors,
                           std::size_t steps, std::size_t first, std::size_t burn, int *invalid) {
        auto i = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;
        if (i >= n) return;
        auto z = p[i];
        auto r = rng[i];
        Random mr;
        if (c.stochastic) mr = mod[i];
        for (std::size_t j = 0; j < steps; ++j) {
            double g;
            if (c.stochastic) {
                double u = 1.0 - curand_uniform_double(&mr);
                z.in_a = z.in_a ? u < c.paa : u >= c.pbb;
                g = z.in_a ? c.fa : c.fb;
            } else g = factors[j];
            const float f = force(c, seg, ns, y, z.x, g);
            if (c.inertial) {
                const auto u = curand_normal2(&r);
                const float B = float(c.B), C = float(c.C), a = float(c.a), q = float(c.q);
                const float v = float(z.v), d = float(z.d);
                const float ex = float(c.xx) * u.x + float(c.xy) * u.y;
                const float ev = float(c.vx) * u.x + float(c.vy) * u.y;
                const double xp = z.x + double(B * v + C * f + ex);
                if (!isfinite(xp)) {
                    atomicExch(invalid, 1);
                    return;
                }
                const float k = 0.5f * f + 0.5f * force(c, seg, ns, y, xp, g);
                z.x += double(B * v + C * k + ex);
                z.v = a * v + q * k + ev;
                z.cv += double(B * d + C * k);
                z.d = a * d + q * k;
            } else {
                const float ex = float(c.xx) * curand_normal(&r);
                const double xp = z.x + double(float(c.h) * f + ex);
                if (!isfinite(xp)) {
                    atomicExch(invalid, 1);
                    return;
                }
                const float dx = float(c.h) * (0.5f * f + 0.5f * force(c, seg, ns, y, xp, g));
                z.x += double(dx) + double(ex);
                z.cv += double(dx);
            }
            if (!isfinite(z.x) || !isfinite(z.v) || !isfinite(z.cv) || !isfinite(z.d)) {
                atomicExch(invalid, 1);
                return;
            }
            if (first + j + 1 == burn) {
                z.xb = z.x;
                z.cv = 0;
            }
        }
        p[i] = z;
        rng[i] = r;
        if (c.stochastic) mod[i] = mr;
    }

    void advance(Context &h, const double *factors, std::size_t n, std::size_t first, std::size_t burn) {
        if (n > 1024) throw std::invalid_argument("CUDA batch too large");
        if (!h.c.stochastic) h.factors.upload(factors, n);
        check(cudaMemset(h.invalid.p, 0, sizeof(int)));
        evolve<<<(h.n - 1) / 256 + 1,256>>>(h.c, h.segments.p, h.ns, h.samples.p, h.particles.p,
                                            h.rng.p, h.mod.p, h.n, h.factors.p, n, first, burn, h.invalid.p);
        check(cudaGetLastError());
        int bad = 0;
        check(cudaMemcpy(&bad, h.invalid.p, sizeof(int), cudaMemcpyDeviceToHost));
        if (bad) throw std::runtime_error("Non-finite CUDA trajectory");
    }

    void snapshot(Context &h, Particle *dst) {
        check(cudaMemcpy(dst, h.particles.p, h.n * sizeof(Particle), cudaMemcpyDeviceToHost));
    }
}
