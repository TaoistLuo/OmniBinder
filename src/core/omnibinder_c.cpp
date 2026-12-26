/**************************************************************************************************
 * @file        omnibinder_c.cpp
 * @brief       OmniBinder C 语言接口封装实现
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2026-02-28
 *************************************************************************************************/
#include "omnibinder/omnibinder_c.h"
#include "omnibinder/omnibinder_c_view.h"
#include "omnibinder/omnibinder.h"
#include "buffer_read_utils.h"
#include <cstring>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

/* ============================================================
 * 编译期校验：C 错误码宏必须与 C++ ErrorCode 同值（避免手抄子集漂移）
 * ============================================================ */
static_assert(OMNI_OK == static_cast<int>(omnibinder::ErrorCode::OK), "OMNI_OK mismatch");
static_assert(OMNI_ERR_UNKNOWN == static_cast<int>(omnibinder::ErrorCode::ERR_UNKNOWN), "OMNI_ERR_UNKNOWN mismatch");
static_assert(OMNI_ERR_INVALID_PARAM == static_cast<int>(omnibinder::ErrorCode::ERR_INVALID_PARAM), "OMNI_ERR_INVALID_PARAM mismatch");
static_assert(OMNI_ERR_OUT_OF_MEMORY == static_cast<int>(omnibinder::ErrorCode::ERR_OUT_OF_MEMORY), "OMNI_ERR_OUT_OF_MEMORY mismatch");
static_assert(OMNI_ERR_TIMEOUT == static_cast<int>(omnibinder::ErrorCode::ERR_TIMEOUT), "OMNI_ERR_TIMEOUT mismatch");
static_assert(OMNI_ERR_NOT_INITIALIZED == static_cast<int>(omnibinder::ErrorCode::ERR_NOT_INITIALIZED), "OMNI_ERR_NOT_INITIALIZED mismatch");
static_assert(OMNI_ERR_NOT_RUNNING == static_cast<int>(omnibinder::ErrorCode::ERR_NOT_RUNNING), "OMNI_ERR_NOT_RUNNING mismatch");
static_assert(OMNI_ERR_CONNECT_FAILED == static_cast<int>(omnibinder::ErrorCode::ERR_CONNECT_FAILED), "OMNI_ERR_CONNECT_FAILED mismatch");
static_assert(OMNI_ERR_CONNECTION_CLOSED == static_cast<int>(omnibinder::ErrorCode::ERR_CONNECTION_CLOSED), "OMNI_ERR_CONNECTION_CLOSED mismatch");
static_assert(OMNI_ERR_SEND_FAILED == static_cast<int>(omnibinder::ErrorCode::ERR_SEND_FAILED), "OMNI_ERR_SEND_FAILED mismatch");
static_assert(OMNI_ERR_RECV_FAILED == static_cast<int>(omnibinder::ErrorCode::ERR_RECV_FAILED), "OMNI_ERR_RECV_FAILED mismatch");
static_assert(OMNI_ERR_SERVICE_NOT_FOUND == static_cast<int>(omnibinder::ErrorCode::ERR_SERVICE_NOT_FOUND), "OMNI_ERR_SERVICE_NOT_FOUND mismatch");
static_assert(OMNI_ERR_INVOKE_FAILED == static_cast<int>(omnibinder::ErrorCode::ERR_INVOKE_FAILED), "OMNI_ERR_INVOKE_FAILED mismatch");
static_assert(OMNI_ERR_REGISTER_FAILED == static_cast<int>(omnibinder::ErrorCode::ERR_REGISTER_FAILED), "OMNI_ERR_REGISTER_FAILED mismatch");
static_assert(OMNI_ERR_IDL_MISMATCH == static_cast<int>(omnibinder::ErrorCode::ERR_IDL_MISMATCH), "OMNI_ERR_IDL_MISMATCH mismatch");
static_assert(OMNI_ERR_SERIALIZE == static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE), "OMNI_ERR_SERIALIZE mismatch");
static_assert(OMNI_ERR_DESERIALIZE == static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE), "OMNI_ERR_DESERIALIZE mismatch");

/* ============================================================
 * 内部结构体定义
 * ============================================================ */

struct omni_buffer_t {
    omnibinder::Buffer buf;
    bool read_ok;
    int32_t error_code;

    omni_buffer_t() : read_ok(true), error_code(0) {}
    omni_buffer_t(const uint8_t* data, size_t len) : buf(data, len), read_ok(true), error_code(0) {}
};

/*
 * @brief  C 服务桥接：将 C++ Service 的 onInvoke 转发到 C 回调
 */
class CServiceBridge : public omnibinder::Service {
public:
    CServiceBridge(const char* name, uint32_t interface_id,
                   omni_invoke_callback_t callback, void* user_data)
        : Service(name)
        , callback_(callback)
        , user_data_(user_data)
        , client_connected_(NULL)
        , client_disconnected_(NULL)
        , client_user_data_(NULL)
    {
        iface_.interface_id = interface_id;
        iface_.name = name;
    }

    const char* serviceName() const override { return name().c_str(); }
    const omnibinder::InterfaceInfo& interfaceInfo() const override { return iface_; }

    struct TopicDeclaration {
        std::string name;
        uint32_t idl_hash;
        uint32_t period_ms;
    };

    void addTopic(const char* topic_name, uint32_t idl_hash, uint32_t period_ms) {
        TopicDeclaration declaration;
        declaration.name = topic_name ? topic_name : "";
        declaration.idl_hash = idl_hash;
        declaration.period_ms = period_ms;
        topics_.push_back(declaration);
    }

    void addMethod(uint32_t method_id, const char* method_name,
                   const char* param_types, const char* return_type,
                   uint32_t idl_hash) {
        omnibinder::MethodInfo mi(
            method_id,
            method_name ? method_name : "",
            param_types ? param_types : "",
            return_type ? return_type : "void");
        mi.idl_hash = idl_hash;
        iface_.methods.push_back(mi);
    }

    void* userData() const { return user_data_; }

    omnibinder::InterfaceInfo iface_;

protected:
    void onStart() override {
        for (size_t i = 0; i < topics_.size(); ++i) {
            declarePublishedTopic(topics_[i].name, topics_[i].idl_hash,
                                  topics_[i].period_ms);
        }
    }

    void onClientConnected(const std::string& client_info) override {
        if (client_connected_) {
            client_connected_(client_info.c_str(), client_user_data_);
        }
    }

    void onClientDisconnected(const std::string& client_info) override {
        if (client_disconnected_) {
            client_disconnected_(client_info.c_str(), client_user_data_);
        }
    }

public:
    void setClientCallbacks(omni_service_client_callback_t on_connected,
                            omni_service_client_callback_t on_disconnected,
                            void* user_data) {
        client_connected_ = on_connected;
        client_disconnected_ = on_disconnected;
        client_user_data_ = user_data;
    }

protected:
    int onInvoke(uint32_t method_id, const omnibinder::Buffer& request,
                  omnibinder::Buffer& response) override {
        /* 将 C++ Buffer 包装为 omni_buffer_t 供 C 回调使用 */
        omni_buffer_t req_wrap;
        req_wrap.buf = omnibinder::Buffer(request.data(), request.size());

        omni_buffer_t resp_wrap;

        if (!callback_) {
            return static_cast<int>(omnibinder::ErrorCode::ERR_INVOKE_FAILED);
        }

        int status = callback_(method_id, &req_wrap, &resp_wrap, user_data_);
        if (status != 0) {
            return status;
        }

        /* 将 C 回调写入的响应数据拷贝回 C++ Buffer */
        if (resp_wrap.buf.size() > 0) {
            if (!response.writeRaw(resp_wrap.buf.data(), resp_wrap.buf.size())) {
                return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);
            }
        }

        return 0;
    }

private:
    omni_invoke_callback_t callback_;
    void* user_data_;
    omni_service_client_callback_t client_connected_;
    omni_service_client_callback_t client_disconnected_;
    void* client_user_data_;
    std::vector<TopicDeclaration> topics_;
};

struct omni_service_t {
    CServiceBridge* bridge;
};

struct omni_runtime_t {
    omnibinder::OmniRuntime runtime;
};

namespace {

inline void markReadError(omni_buffer_t* buf) {
    buf->read_ok = false;
    buf->error_code = static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE);
}

}

/* ============================================================
 * Buffer API 实现
 * ============================================================ */

extern "C" {

omni_buffer_t* omni_buffer_create(void) {
    return new (std::nothrow) omni_buffer_t();
}

omni_buffer_t* omni_buffer_create_from(const uint8_t* data, size_t len) {
    return new (std::nothrow) omni_buffer_t(data, len);
}

void omni_buffer_destroy(omni_buffer_t* buf) {
    delete buf;
}

void omni_buffer_reset(omni_buffer_t* buf) {
    if (buf) {
        buf->buf.reset();
        buf->read_ok = true;
        buf->error_code = 0;
    }
}

const uint8_t* omni_buffer_data(const omni_buffer_t* buf) {
    return buf ? buf->buf.data() : NULL;
}

size_t omni_buffer_size(const omni_buffer_t* buf) {
    return buf ? buf->buf.size() : 0;
}

size_t omni_buffer_remaining(const omni_buffer_t* buf) {
    return buf ? buf->buf.remaining() : 0;
}

size_t omni_buffer_write_position(const omni_buffer_t* buf) {
    return buf ? buf->buf.writePosition() : 0;
}

void omni_buffer_set_write_position(omni_buffer_t* buf, size_t pos) {
    if (buf) {
        buf->buf.setWritePosition(pos);
    }
}

int omni_buffer_read_ok(const omni_buffer_t* buf) {
    return (buf && buf->read_ok) ? 1 : 0;
}

int omni_buffer_write_ok(const omni_buffer_t* buf) {
    return (buf && buf->buf.writeOk()) ? 1 : 0;
}

void omni_buffer_clear_error(omni_buffer_t* buf) {
    if (buf) {
        buf->read_ok = true;
        buf->error_code = 0;
    }
}

void omni_buffer_mark_error(omni_buffer_t* buf, int32_t error_code) {
    if (buf) {
        buf->read_ok = false;
        buf->error_code = error_code;
    }
}

int32_t omni_buffer_error(const omni_buffer_t* buf) {
    return buf ? buf->error_code : 0;
}

/* 写入 */
void omni_buffer_write_bool(omni_buffer_t* buf, uint8_t val) {
    if (buf) (void)buf->buf.writeBool(val != 0);
}
void omni_buffer_write_int8(omni_buffer_t* buf, int8_t val) {
    if (buf) (void)buf->buf.writeInt8(val);
}
void omni_buffer_write_uint8(omni_buffer_t* buf, uint8_t val) {
    if (buf) (void)buf->buf.writeUint8(val);
}
void omni_buffer_write_int16(omni_buffer_t* buf, int16_t val) {
    if (buf) (void)buf->buf.writeInt16(val);
}
void omni_buffer_write_uint16(omni_buffer_t* buf, uint16_t val) {
    if (buf) (void)buf->buf.writeUint16(val);
}
void omni_buffer_write_int32(omni_buffer_t* buf, int32_t val) {
    if (buf) (void)buf->buf.writeInt32(val);
}
void omni_buffer_write_uint32(omni_buffer_t* buf, uint32_t val) {
    if (buf) (void)buf->buf.writeUint32(val);
}
void omni_buffer_write_int64(omni_buffer_t* buf, int64_t val) {
    if (buf) (void)buf->buf.writeInt64(val);
}
void omni_buffer_write_uint64(omni_buffer_t* buf, uint64_t val) {
    if (buf) (void)buf->buf.writeUint64(val);
}
void omni_buffer_write_float32(omni_buffer_t* buf, float val) {
    if (buf) (void)buf->buf.writeFloat32(val);
}
void omni_buffer_write_float64(omni_buffer_t* buf, double val) {
    if (buf) (void)buf->buf.writeFloat64(val);
}
void omni_buffer_write_string(omni_buffer_t* buf, const char* val, uint32_t len) {
    if (buf) {
        if (!val) {
            len = 0;
        }
        (void)buf->buf.writeString(val ? val : "", len);
    }
}
void omni_buffer_write_bytes(omni_buffer_t* buf, const uint8_t* data, uint32_t len) {
    if (buf) {
        std::vector<uint8_t> v;
        if (data && len > 0) {
            v.assign(data, data + len);
        }
        (void)buf->buf.writeBytes(v);
    }
}

/* 读取 */
uint8_t omni_buffer_read_bool(omni_buffer_t* buf) {
    if (!buf) return 0;
    bool value = false;
    if (!buf->buf.tryReadBool(value)) {
        markReadError(buf);
        return 0;
    }
    return value ? 1 : 0;
}

int8_t omni_buffer_read_int8(omni_buffer_t* buf) {
    if (!buf) return 0;
    int8_t value = 0;
    if (!buf->buf.tryReadInt8(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

uint8_t omni_buffer_read_uint8(omni_buffer_t* buf) {
    if (!buf) return 0;
    uint8_t value = 0;
    if (!buf->buf.tryReadUint8(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

int16_t omni_buffer_read_int16(omni_buffer_t* buf) {
    if (!buf) return 0;
    int16_t value = 0;
    if (!buf->buf.tryReadInt16(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

uint16_t omni_buffer_read_uint16(omni_buffer_t* buf) {
    if (!buf) return 0;
    uint16_t value = 0;
    if (!buf->buf.tryReadUint16(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

int32_t omni_buffer_read_int32(omni_buffer_t* buf) {
    if (!buf) return 0;
    int32_t value = 0;
    if (!buf->buf.tryReadInt32(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

uint32_t omni_buffer_read_uint32(omni_buffer_t* buf) {
    if (!buf) return 0;
    uint32_t value = 0;
    if (!buf->buf.tryReadUint32(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

int64_t omni_buffer_read_int64(omni_buffer_t* buf) {
    if (!buf) return 0;
    int64_t value = 0;
    if (!buf->buf.tryReadInt64(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

uint64_t omni_buffer_read_uint64(omni_buffer_t* buf) {
    if (!buf) return 0;
    uint64_t value = 0;
    if (!buf->buf.tryReadUint64(value)) {
        markReadError(buf);
        return 0;
    }
    return value;
}

float omni_buffer_read_float32(omni_buffer_t* buf) {
    if (!buf) return 0.0f;
    float value = 0.0f;
    if (!buf->buf.tryReadFloat32(value)) {
        markReadError(buf);
        return 0.0f;
    }
    return value;
}

double omni_buffer_read_float64(omni_buffer_t* buf) {
    if (!buf) return 0.0;
    double value = 0.0;
    if (!buf->buf.tryReadFloat64(value)) {
        markReadError(buf);
        return 0.0;
    }
    return value;
}

char* omni_buffer_read_string(omni_buffer_t* buf, uint32_t* out_len) {
    if (!buf) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    std::string value;
    if (!buf->buf.tryReadString(value)) {
        markReadError(buf);
        if (out_len) *out_len = 0;
        return NULL;
    }
    uint32_t len = static_cast<uint32_t>(value.size());
    char* result = (char*)omni_malloc(len + 1);
    if (result) {
        memcpy(result, value.c_str(), len + 1);
    } else {
        // 分配失败：置读错误，生成的反序列化器据 read_ok 判定失败
        markReadError(buf);
        if (out_len) *out_len = 0;
        return NULL;
    }
    if (out_len) *out_len = len;
    return result;
}

uint8_t* omni_buffer_read_bytes(omni_buffer_t* buf, uint32_t* out_len) {
    if (!buf) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    std::vector<uint8_t> value;
    if (!buf->buf.tryReadBytes(value)) {
        markReadError(buf);
        if (out_len) *out_len = 0;
        return NULL;
    }
    uint32_t len = static_cast<uint32_t>(value.size());
    if (len == 0) {
        if (out_len) *out_len = 0;
        return NULL;
    }
    uint8_t* result = (uint8_t*)omni_malloc(len);
    if (!result) {
        // 分配失败：置读错误，生成的反序列化器据 read_ok 判定失败
        markReadError(buf);
        if (out_len) *out_len = 0;
        return NULL;
    }
    memcpy(result, value.data(), len);
    if (out_len) *out_len = len;
    return result;
}

/* ============================================================
 * BufferView 零拷贝读取
 * ============================================================ */

static void markViewError(omni_buffer_view_t* view) {
    if (view) view->ok = 0;
}

static int viewCanRead(const omni_buffer_view_t* view, size_t n) {
    return view && view->ok && view->pos <= view->size && n <= view->size - view->pos;
}

void omni_buffer_view_init(omni_buffer_view_t* view, const uint8_t* data, size_t len) {
    if (!view) return;
    view->data = data;
    view->size = len;
    view->pos = 0;
    view->ok = (data != NULL || len == 0) ? 1 : 0;
}

void omni_buffer_view_from_buffer(omni_buffer_view_t* view, const omni_buffer_t* buf) {
    if (!view) return;
    if (!buf) {
        omni_buffer_view_init(view, NULL, 0);
        view->ok = 0;
        return;
    }
    omni_buffer_view_init(view, omni_buffer_data(buf), omni_buffer_size(buf));
}

uint8_t omni_buffer_view_read_bool(omni_buffer_view_t* view) {
    bool value = false;
    if (!view || !viewCanRead(view, 1) ||
        !omnibinder::buffer_read::readBool(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value ? 1 : 0;
}

int8_t omni_buffer_view_read_int8(omni_buffer_view_t* view) {
    int8_t value = 0;
    if (!view || !viewCanRead(view, 1) ||
        !omnibinder::buffer_read::readInt8(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

uint8_t omni_buffer_view_read_uint8(omni_buffer_view_t* view) {
    uint8_t value = 0;
    if (!view || !viewCanRead(view, 1) ||
        !omnibinder::buffer_read::readUint8(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

int16_t omni_buffer_view_read_int16(omni_buffer_view_t* view) {
    int16_t value = 0;
    if (!view || !viewCanRead(view, 2) ||
        !omnibinder::buffer_read::readInt16(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

uint16_t omni_buffer_view_read_uint16(omni_buffer_view_t* view) {
    uint16_t value = 0;
    if (!view || !viewCanRead(view, 2) ||
        !omnibinder::buffer_read::readUint16(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

int32_t omni_buffer_view_read_int32(omni_buffer_view_t* view) {
    int32_t value = 0;
    if (!view || !viewCanRead(view, 4) ||
        !omnibinder::buffer_read::readInt32(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

uint32_t omni_buffer_view_read_uint32(omni_buffer_view_t* view) {
    uint32_t value = 0;
    if (!view || !viewCanRead(view, 4) ||
        !omnibinder::buffer_read::readUint32(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

int64_t omni_buffer_view_read_int64(omni_buffer_view_t* view) {
    int64_t value = 0;
    if (!view || !viewCanRead(view, 8) ||
        !omnibinder::buffer_read::readInt64(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

uint64_t omni_buffer_view_read_uint64(omni_buffer_view_t* view) {
    uint64_t value = 0;
    if (!view || !viewCanRead(view, 8) ||
        !omnibinder::buffer_read::readUint64(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0;
    }
    return value;
}

float omni_buffer_view_read_float32(omni_buffer_view_t* view) {
    float value = 0.0f;
    if (!view || !viewCanRead(view, 4) ||
        !omnibinder::buffer_read::readFloat32(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0.0f;
    }
    return value;
}

double omni_buffer_view_read_float64(omni_buffer_view_t* view) {
    double value = 0.0;
    if (!view || !viewCanRead(view, 8) ||
        !omnibinder::buffer_read::readFloat64(view->data, view->size, view->pos, value)) {
        markViewError(view);
        return 0.0;
    }
    return value;
}

const char* omni_buffer_view_read_string(omni_buffer_view_t* view, uint32_t* out_len) {
    if (out_len) *out_len = 0;
    uint32_t len = 0;
    size_t start = view ? view->pos : 0;
    if (!view || !viewCanRead(view, 4) ||
        !omnibinder::buffer_read::readUint32(view->data, view->size, view->pos, len) ||
        !viewCanRead(view, len)) {
        if (view) view->pos = start;
        markViewError(view);
        return NULL;
    }
    const char* result = reinterpret_cast<const char*>(view->data + view->pos);
    view->pos += len;
    if (out_len) *out_len = len;
    return result;
}

const uint8_t* omni_buffer_view_read_bytes(omni_buffer_view_t* view, uint32_t* out_len) {
    if (out_len) *out_len = 0;
    uint32_t len = 0;
    size_t start = view ? view->pos : 0;
    if (!view || !viewCanRead(view, 4) ||
        !omnibinder::buffer_read::readUint32(view->data, view->size, view->pos, len) ||
        !viewCanRead(view, len)) {
        if (view) view->pos = start;
        markViewError(view);
        return NULL;
    }
    const uint8_t* result = view->data + view->pos;
    view->pos += len;
    if (out_len) *out_len = len;
    return result;
}

int omni_buffer_view_ok(const omni_buffer_view_t* view) {
    return (view && view->ok) ? 1 : 0;
}

size_t omni_buffer_view_position(const omni_buffer_view_t* view) {
    return view ? view->pos : 0;
}

int omni_buffer_view_set_position(omni_buffer_view_t* view, size_t pos) {
    if (!view || pos > view->size) {
        markViewError(view);
        return 0;
    }
    view->pos = pos;
    return 1;
}

/* ============================================================
 * Service API 实现
 * ============================================================ */

omni_service_t* omni_service_create(const char* name, uint32_t interface_id,
    omni_invoke_callback_t callback, void* user_data)
{
    if (!name) return NULL;
    omni_service_t* svc = new (std::nothrow) omni_service_t();
    if (!svc) return NULL;
    try {
        svc->bridge = new CServiceBridge(name, interface_id, callback, user_data);
    } catch (...) {
        // 分配/构造失败：不向 extern "C" 边界抛出异常
        delete svc;
        return NULL;
    }
    return svc;
}

void omni_service_destroy(omni_service_t* svc) {
    if (svc) {
        delete svc->bridge;
        delete svc;
    }
}

void* omni_service_get_user_data(omni_service_t* svc) {
    return svc ? svc->bridge->userData() : NULL;
}

void omni_service_set_client_callbacks(omni_service_t* svc,
    omni_service_client_callback_t on_connected,
    omni_service_client_callback_t on_disconnected,
    void* user_data)
{
    if (svc && svc->bridge) {
        svc->bridge->setClientCallbacks(on_connected, on_disconnected, user_data);
    }
}

void omni_service_add_method(omni_service_t* svc, uint32_t method_id, const char* method_name) {
    omni_service_add_method_ex(svc, method_id, method_name, "", "void", 0);
}

void omni_service_add_method_ex(omni_service_t* svc, uint32_t method_id, const char* method_name,
    const char* param_types, const char* return_type, uint32_t idl_hash)
{
    if (svc && svc->bridge) {
        svc->bridge->addMethod(method_id, method_name, param_types, return_type, idl_hash);
    }
}

void omni_service_add_topic(omni_service_t* svc, const char* topic_name,
                            uint32_t idl_hash, uint32_t period_ms) {
    if (svc && svc->bridge) {
        svc->bridge->addTopic(topic_name, idl_hash, period_ms);
    }
}

uint16_t omni_service_port(const omni_service_t* svc) {
    return (svc && svc->bridge) ? svc->bridge->port() : 0;
}

void omni_service_set_register_host(omni_service_t* svc, const char* host) {
    if (svc && svc->bridge) {
        svc->bridge->setRegisterHost(host ? host : "");
    }
}

const char* omni_service_get_register_host(const omni_service_t* svc) {
    if (!svc || !svc->bridge) {
        return NULL;
    }
    return svc->bridge->getRegisterHost().c_str();
}

void omni_service_set_instance_id(omni_service_t* svc, const char* instance_id) {
    if (svc && svc->bridge) {
        svc->bridge->setInstanceId(instance_id ? instance_id : "");
    }
}

/* ============================================================
 * Runtime API 实现
 * ============================================================ */

omni_runtime_t* omni_runtime_create(void) {
    try {
        return new omni_runtime_t();
    } catch (...) {
        // 分配/构造失败：不向 extern "C" 边界抛出异常
        return NULL;
    }
}

void omni_runtime_destroy(omni_runtime_t* runtime) {
    delete runtime;
}

int omni_runtime_init(omni_runtime_t* runtime, const char* sm_host, uint16_t sm_port) {
    if (!runtime || !sm_host) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.init(sm_host, sm_port);
}

int omni_runtime_start(omni_runtime_t* runtime) {
    if (!runtime) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.start();
}

int omni_runtime_start_ex(omni_runtime_t* runtime, int poll_timeout_ms,
                          omni_runtime_tick_fn on_tick, void* user_data) {
    if (!runtime) return OMNI_ERR_INVALID_PARAM;
    omnibinder::LoopTickCallback tick;
    if (on_tick) {
        tick = [on_tick, user_data]() { on_tick(user_data); };
    }
    return runtime->runtime.start(poll_timeout_ms, tick);
}

void omni_runtime_set_register_host(omni_runtime_t* runtime, const char* host) {
    if (runtime) {
        runtime->runtime.setRegisterHost(host ? host : "");
    }
}

const char* omni_runtime_get_register_host(const omni_runtime_t* runtime) {
    if (!runtime) {
        return NULL;
    }
    // getRegisterHost() 按值返回，用线程局部缓冲持有拷贝，
    // 保证返回指针在下次调用前有效
    static thread_local std::string holder;
    holder = runtime->runtime.getRegisterHost();
    return holder.c_str();
}

void omni_runtime_set_heartbeat_policy(omni_runtime_t* runtime,
                                       uint32_t interval_ms, uint32_t timeout_ms) {
    if (runtime) runtime->runtime.setHeartbeatPolicy(interval_ms, timeout_ms);
}

void omni_runtime_set_default_timeout(omni_runtime_t* runtime, uint32_t timeout_ms) {
    if (runtime) runtime->runtime.setDefaultTimeout(timeout_ms);
}

void omni_runtime_set_worker_threads(omni_runtime_t* runtime, uint32_t threads) {
    if (runtime) runtime->runtime.setWorkerThreads(threads);
}

void omni_runtime_set_worker_queue_limit(omni_runtime_t* runtime,
                                         uint32_t waiting_limit) {
    if (runtime) runtime->runtime.setWorkerQueueLimit(waiting_limit);
}

void omni_runtime_set_host_id(omni_runtime_t* runtime, const char* host_id) {
    if (runtime) {
        runtime->runtime.setHostId(host_id ? host_id : "");
    }
}

const char* omni_runtime_host_id(const omni_runtime_t* runtime) {
    if (!runtime) return NULL;
    // hostId() 按值返回，用线程局部缓冲持有拷贝，保证返回指针在下次调用前有效
    static thread_local std::string holder;
    holder = runtime->runtime.hostId();
    return holder.c_str();
}

void omni_runtime_set_runtime_id(omni_runtime_t* runtime, const char* runtime_id) {
    if (runtime) {
        runtime->runtime.setRuntimeId(runtime_id ? runtime_id : "");
    }
}

const char* omni_runtime_runtime_id(const omni_runtime_t* runtime) {
    if (!runtime) return NULL;
    static thread_local std::string holder;
    holder = runtime->runtime.runtimeId();
    return holder.c_str();
}

void omni_runtime_stop(omni_runtime_t* runtime) {
    if (runtime) runtime->runtime.stop();
}

int omni_runtime_is_running(const omni_runtime_t* runtime) {
    return runtime ? runtime->runtime.isRunning() : 0;
}

int omni_runtime_is_ready(const omni_runtime_t* runtime) {
    return runtime ? runtime->runtime.isReady() : 0;
}

int omni_runtime_register_service(omni_runtime_t* runtime, omni_service_t* svc) {
    if (!runtime || !svc || !svc->bridge) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.registerService(svc->bridge);
}

int omni_runtime_unregister_service(omni_runtime_t* runtime, omni_service_t* svc) {
    if (!runtime || !svc || !svc->bridge) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.unregisterService(svc->bridge);
}

int omni_runtime_invoke(omni_runtime_t* runtime, const char* service_name,
    uint32_t interface_id, uint32_t method_id, uint32_t idl_hash,
    const omni_buffer_t* request, omni_buffer_t* response,
    uint32_t timeout_ms)
{
    if (!runtime || !service_name || !request || !response) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.invoke(service_name, interface_id, method_id, idl_hash,
                                 request->buf, response->buf, timeout_ms);
}

int omni_runtime_invoke_oneway(omni_runtime_t* runtime, const char* service_name,
    uint32_t interface_id, uint32_t method_id, uint32_t idl_hash,
    const omni_buffer_t* request)
{
    if (!runtime || !service_name || !request) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.invokeOneWay(service_name, interface_id, method_id, idl_hash, request->buf);
}

int omni_runtime_connect_service(omni_runtime_t* runtime, const char* service_name) {
    if (!runtime || !service_name) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.connectService(service_name);
}

int omni_runtime_disconnect_service(omni_runtime_t* runtime, const char* service_name) {
    if (!runtime || !service_name) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.disconnectService(service_name);
}

int omni_runtime_list_instances(omni_runtime_t* runtime, const char* service_name,
    omni_instance_callback_t callback, void* user_data)
{
    if (!runtime || !service_name || !callback) return OMNI_ERR_INVALID_PARAM;
    std::vector<omnibinder::ServiceInfo> instances;
    int ret = runtime->runtime.listServiceInstances(service_name, instances);
    if (ret != 0) return ret;
    for (size_t i = 0; i < instances.size(); ++i) {
        omni_service_instance_t info;
        info.service_name = instances[i].name.c_str();
        info.host_id = instances[i].host_id.c_str();
        info.instance_id = instances[i].instance_id.c_str();
        info.host = instances[i].host.c_str();
        info.port = instances[i].port;
        callback(&info, user_data);
    }
    return 0;
}

int omni_runtime_connect_service_instance(omni_runtime_t* runtime, const char* service_name,
    const char* host_id, const char* instance_id)
{
    if (!runtime || !service_name || !instance_id) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.connectServiceInstance(service_name, host_id ? host_id : "", instance_id);
}

int omni_runtime_disconnect_service_instance(omni_runtime_t* runtime, const char* service_name,
    const char* host_id, const char* instance_id)
{
    if (!runtime || !service_name || !instance_id) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.disconnectServiceInstance(service_name, host_id ? host_id : "", instance_id);
}

int omni_runtime_invoke_instance(omni_runtime_t* runtime, const char* service_name,
    const char* host_id, const char* instance_id,
    uint32_t interface_id, uint32_t method_id, uint32_t idl_hash,
    const omni_buffer_t* request, omni_buffer_t* response,
    uint32_t timeout_ms)
{
    if (!runtime || !service_name || !instance_id || !request || !response) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.invoke(omnibinder::makeServiceConnectionKey(service_name, instance_id),
                                   interface_id, method_id, idl_hash,
                                   request->buf, response->buf, timeout_ms);
}

int omni_runtime_invoke_oneway_instance(omni_runtime_t* runtime, const char* service_name,
    const char* host_id, const char* instance_id,
    uint32_t interface_id, uint32_t method_id, uint32_t idl_hash,
    const omni_buffer_t* request)
{
    if (!runtime || !service_name || !instance_id || !request) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.invokeOneWay(omnibinder::makeServiceConnectionKey(service_name, instance_id),
                                         interface_id, method_id, idl_hash, request->buf);
}

int omni_runtime_is_service_connected(const omni_runtime_t* runtime, const char* service_name) {
    if (!runtime || !service_name) return 0;
    return runtime->runtime.isServiceConnected(service_name) ? 1 : 0;
}

int omni_runtime_is_service_instance_connected(const omni_runtime_t* runtime,
    const char* service_name, const char* host_id, const char* instance_id)
{
    if (!runtime || !service_name || !instance_id) return 0;
    return runtime->runtime.isServiceInstanceConnected(
        service_name, host_id ? host_id : "", instance_id) ? 1 : 0;
}

const char* omni_runtime_service_connection_key(const char* service_name,
    const char* host_id, const char* instance_id)
{
    static thread_local std::string holder;
    if (!service_name || !instance_id) {
        holder.clear();
        return holder.c_str();
    }
    holder = omnibinder::makeServiceConnectionKey(service_name, instance_id);
    return holder.c_str();
}

void omni_runtime_enable_auto_reconnect(omni_runtime_t* runtime, const char* service_name, int enable) {
    if (!runtime || !service_name) return;
    runtime->runtime.enableAutoReconnect(service_name, enable != 0);
}

void omni_runtime_set_reconnect_interval(omni_runtime_t* runtime, const char* service_name, uint32_t interval_ms) {
    if (!runtime || !service_name) return;
    runtime->runtime.setReconnectInterval(service_name, interval_ms);
}

void omni_runtime_start_heartbeat(omni_runtime_t* runtime, const char* service_name, uint32_t interval_ms, uint32_t timeout_ms) {
    if (!runtime || !service_name) return;
    runtime->runtime.startHeartbeat(service_name, interval_ms, timeout_ms);
}

void omni_runtime_stop_heartbeat(omni_runtime_t* runtime, const char* service_name) {
    if (!runtime || !service_name) return;
    runtime->runtime.stopHeartbeat(service_name);
}

int omni_runtime_publish_topic(omni_runtime_t* runtime, const char* topic_name,
    uint32_t idl_hash, uint32_t period_ms)
{
    if (!runtime || !topic_name) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.publishTopic(topic_name, idl_hash, period_ms);
}

int omni_runtime_publish_topic_key(omni_runtime_t* runtime, const char* topic_name,
    uint32_t idl_hash, uint64_t key, const omni_buffer_t* value)
{
    if (!runtime || !topic_name || !value) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.publishTopicKey(topic_name, idl_hash, key, value->buf);
}

int omni_runtime_remove_topic_key(omni_runtime_t* runtime, const char* topic_name,
    uint64_t key)
{
    if (!runtime || !topic_name) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.removeTopicKey(topic_name, key);
}

static omnibinder::TopicKeyedCallback makeCTopicKeyedCallback(
    omni_topic_keyed_callback_t callback, void* user_data) {
    return [callback, user_data](const omnibinder::TopicKeyedUpdate& update,
                                 const omnibinder::Buffer& value) {
        omni_buffer_t wrap;
        wrap.buf = omnibinder::Buffer(value.data(), value.size());
        int flags = 0;
        if (update.removed) flags |= OMNI_TOPIC_FLAG_REMOVED;
        if (update.snapshot) flags |= OMNI_TOPIC_FLAG_SNAPSHOT;
        if (update.reset) flags |= OMNI_TOPIC_FLAG_RESET;
        if (update.snapshot_end) flags |= OMNI_TOPIC_FLAG_SNAPSHOT_END;
        callback(update.topic_id, update.publisher_service.c_str(),
                 update.host_id.c_str(), update.instance_id.c_str(),
                 update.epoch, update.key, update.version, flags, &wrap, user_data);
    };
}

int omni_runtime_subscribe_topic_key(omni_runtime_t* runtime, const char* topic_name,
    uint32_t expected_idl_hash, omni_topic_keyed_callback_t callback, void* user_data)
{
    if (!runtime || !topic_name || !callback) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.subscribeTopicKey(topic_name, expected_idl_hash,
        makeCTopicKeyedCallback(callback, user_data), nullptr);
}

int omni_runtime_unsubscribe_topic_key(omni_runtime_t* runtime, const char* topic_name) {
    if (!runtime || !topic_name) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.unsubscribeTopicKey(topic_name);
}

int omni_runtime_subscribe_topic_key_for_service(omni_runtime_t* runtime,
    const char* publisher_service, const char* topic_name,
    uint32_t expected_idl_hash, omni_topic_keyed_callback_t callback, void* user_data)
{
    if (!runtime || !publisher_service || !topic_name || !callback) {
        return OMNI_ERR_INVALID_PARAM;
    }
    return runtime->runtime.subscribeTopicKey(
        omnibinder::TopicSubscriptionSelector::service(publisher_service),
        topic_name, expected_idl_hash,
        makeCTopicKeyedCallback(callback, user_data), nullptr);
}

int omni_runtime_unsubscribe_topic_key_for_service(omni_runtime_t* runtime,
    const char* publisher_service, const char* topic_name)
{
    if (!runtime || !publisher_service || !topic_name) {
        return OMNI_ERR_INVALID_PARAM;
    }
    return runtime->runtime.unsubscribeTopicKey(
        omnibinder::TopicSubscriptionSelector::service(publisher_service),
        topic_name);
}

int omni_runtime_watch_services(omni_runtime_t* runtime,
    const omni_service_watch_request_t* requests, uint32_t count,
    omni_service_watch_callback_t callback, void* user_data,
    uint64_t* out_watch_id)
{
    if (!runtime || !requests || count == 0 || !callback || !out_watch_id) {
        return OMNI_ERR_INVALID_PARAM;
    }
    std::vector<omnibinder::ServiceWatchRequest> filters;
    filters.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (!requests[i].service_name) return OMNI_ERR_INVALID_PARAM;
        filters.push_back(omnibinder::ServiceWatchRequest(
            requests[i].service_name,
            requests[i].host_id ? requests[i].host_id : "",
            requests[i].instance_id ? requests[i].instance_id : ""));
    }
    omnibinder::ServiceWatchCallback cb =
        [callback, user_data](uint64_t watch_id,
                              const omnibinder::ServiceIdentity& identity,
                              bool online) {
            callback(watch_id, identity.name.c_str(), identity.host_id.c_str(),
                     identity.instance_id.c_str(), online ? 1 : 0, user_data);
        };
    return runtime->runtime.watchServices(filters, cb, *out_watch_id);
}

int omni_runtime_unwatch_services(omni_runtime_t* runtime, uint64_t watch_id) {
    if (!runtime || watch_id == 0) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.unwatchServices(watch_id);
}

int omni_runtime_get_stats(omni_runtime_t* runtime, omni_runtime_stats_t* stats) {
    if (!runtime || !stats) return OMNI_ERR_INVALID_PARAM;
    omnibinder::RuntimeStats cpp_stats;
    int ret = runtime->runtime.getStats(cpp_stats);
    if (ret != 0) {
        return ret;
    }
    stats->total_rpc_calls = cpp_stats.total_rpc_calls;
    stats->total_rpc_success = cpp_stats.total_rpc_success;
    stats->total_rpc_failures = cpp_stats.total_rpc_failures;
    stats->total_rpc_timeouts = cpp_stats.total_rpc_timeouts;
    stats->connection_errors = cpp_stats.connection_errors;
    stats->sm_reconnect_attempts = cpp_stats.sm_reconnect_attempts;
    stats->sm_reconnect_successes = cpp_stats.sm_reconnect_successes;
    stats->active_connections = cpp_stats.active_connections;
    stats->tcp_connections = cpp_stats.tcp_connections;
    stats->shm_connections = cpp_stats.shm_connections;
    return 0;
}

int omni_runtime_reset_stats(omni_runtime_t* runtime) {
    if (!runtime) return OMNI_ERR_INVALID_PARAM;
    return runtime->runtime.resetStats();
}

/* ============================================================
 * 工具函数
 * ============================================================ */

uint32_t omni_fnv1a_32(const char* str) {
    if (!str) return 0;
    return omnibinder::fnv1a_32(str);
}

} /* extern "C" */
