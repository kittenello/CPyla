#define ORT_API_MANUAL_INIT
#include <filesystem>
#include <mutex>
#include <onnxruntime_cxx_api.h>
#include <pybind11/numpy.h>
#include <pybind11/stl.h>
#include <windows.h>
namespace py = pybind11;
namespace fs = std::filesystem;
using DmlFunc = OrtStatus *(ORT_API_CALL *)(OrtSessionOptions *, int);
static HMODULE load_runtime() {
    wchar_t file[32768]{};
    GetModuleFileNameW(nullptr, file, 32768);
    auto path = fs::path(file).parent_path() / L"Lib/site-packages/onnxruntime/capi/onnxruntime.dll";
    auto dll = LoadLibraryExW(path.c_str(), nullptr,
                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!dll)
        throw std::runtime_error("Cannot load ONNX Runtime");
    auto entry = reinterpret_cast<decltype(&OrtGetApiBase)>(GetProcAddress(dll, "OrtGetApiBase"));
    auto api = entry ? entry()->GetApi(ORT_API_VERSION) : nullptr;
    if (!api)
        throw std::runtime_error("ONNX Runtime API version mismatch");
    Ort::InitApi(api);
    return dll;
}

struct Session {
    Ort::Session session{nullptr};
    std::string provider, input;
    std::vector<std::string> outputs;
    std::vector<int64_t> shape;
    bool bytes;
    Session(py::bytes model, std::string ep, int threads) : provider(ep) {
        char *buffer = nullptr;
        Py_ssize_t size = 0;
        if (PyBytes_AsStringAndSize(model.ptr(), &buffer, &size) < 0)
            throw py::error_already_set();
        py::gil_scoped_release release;
        static HMODULE dll = load_runtime();
        static Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "CPyla");
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(provider == "CPUExecutionProvider" ? threads : 1);
        options.SetInterOpNumThreads(1);
        options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        if (provider == "DmlExecutionProvider") {
            options.DisableMemPattern();
            options.SetExecutionMode(ORT_SEQUENTIAL);
            auto add = reinterpret_cast<DmlFunc>(
                GetProcAddress(dll, "OrtSessionOptionsAppendExecutionProvider_DML"));
            if (!add)
                throw std::runtime_error("DirectML unavailable");
            Ort::ThrowOnError(add(options, 0));
        } else if (provider == "CUDAExecutionProvider" || provider == "TensorrtExecutionProvider") {
            if (provider == "TensorrtExecutionProvider") {
                OrtTensorRTProviderOptions trt{};
                trt.trt_fp16_enable = 1;
                trt.trt_engine_cache_enable = 1;
                trt.trt_engine_cache_path = "trt_cache";
                trt.trt_max_workspace_size = 1ULL << 30;
                trt.trt_max_partition_iterations = 1000;
                trt.trt_min_subgraph_size = 1;
                options.AppendExecutionProvider_TensorRT(trt);
            }
            options.AppendExecutionProvider_CUDA(OrtCUDAProviderOptions{});
        } else if (provider != "CPUExecutionProvider")
            throw std::invalid_argument("unsupported provider");
        session = Ort::Session(env, buffer, size, options);
        if (session.GetInputCount() != 1)
            throw std::invalid_argument("expected one image input");
        Ort::AllocatorWithDefaultOptions allocator;
        input = session.GetInputNameAllocated(0, allocator).get();
        auto info = session.GetInputTypeInfo(0);
        auto tensor = info.GetTensorTypeAndShapeInfo();
        shape = tensor.GetShape();
        bytes = tensor.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8;
        if (!bytes && tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            throw std::invalid_argument("unsupported input");
        for (size_t i = 0; i < session.GetOutputCount(); ++i)
            outputs.emplace_back(session.GetOutputNameAllocated(i, allocator).get());
    }
    py::object metadata() {
        Ort::AllocatorWithDefaultOptions allocator;
        auto metadata = session.GetModelMetadata();
        py::dict values;
        for (auto &key : metadata.GetCustomMetadataMapKeysAllocated(allocator)) {
            auto value = metadata.LookupCustomMetadataMapAllocated(key.get(), allocator);
            if (value)
                values[py::str(key.get())] = py::str(value.get());
        }
        auto obj = py::module_::import("types").attr("SimpleNamespace")();
        obj.attr("custom_metadata_map") = values;
        return obj;
    }
    py::list fields(bool inputs) {
        py::list result;
        auto make = py::module_::import("types").attr("SimpleNamespace");
        if (inputs) {
            auto obj = make();
            obj.attr("name") = input;
            obj.attr("shape") = shape;
            obj.attr("type") = bytes ? "tensor(uint8)" : "tensor(float)";
            result.append(obj);
        } else
            for (auto &name : outputs) {
                auto obj = make();
                obj.attr("name") = name;
                result.append(obj);
            }
        return result;
    }
    py::list run(py::none, py::dict feeds) {
        auto array = feeds[py::str(input)].cast<py::array>();
        if (!(array.flags() & py::array::c_style) || array.ndim() != shape.size() ||
            !array.dtype().is(bytes ? py::dtype::of<uint8_t>() : py::dtype::of<float>()))
            throw std::invalid_argument("invalid frame buffer");
        for (size_t i = 0; i < shape.size(); ++i)
            if (shape[i] != array.shape(i))
                throw std::invalid_argument("invalid frame size");
        auto data = const_cast<void *>(array.data());
        size_t length = array.nbytes();
        std::vector<Ort::Value> tensors;
        {
            py::gil_scoped_release release;
            auto cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
            auto image = Ort::Value::CreateTensor(cpu, data, length, shape.data(), shape.size(),
                                                  bytes ? ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8
                                                        : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT);
            const char *name = input.c_str();
            std::vector<const char *> names;
            for (auto &key : outputs)
                names.push_back(key.c_str());
            tensors = session.Run(Ort::RunOptions{nullptr}, &name, &image, 1, names.data(), names.size());
        }
        py::list result;
        for (auto &tensor : tensors) {
            auto info = tensor.GetTensorTypeAndShapeInfo();
            auto type = info.GetElementType();
            if (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8 && type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
                throw std::invalid_argument("unsupported output");
            auto dims = info.GetShape();
            auto held = new Ort::Value(std::move(tensor));
            py::capsule owner(held, [](void *p) { delete static_cast<Ort::Value *>(p); });
            result.append(py::array(type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8 ? py::dtype::of<uint8_t>()
                                                                                : py::dtype::of<float>(),
                                    dims, held->GetTensorMutableRawData(), owner));
        }
        return result;
    }
};

void bind_runtime(py::module_ &m) {
    py::class_<Session>(m, "Session")
        .def(py::init<py::bytes, std::string, int>())
        .def("get_modelmeta", &Session::metadata)
        .def("get_providers", [](Session &s) { return std::vector{s.provider}; })
        .def("get_inputs", [](Session &s) { return s.fields(true); })
        .def("get_outputs", [](Session &s) { return s.fields(false); })
        .def("run", &Session::run);
}
